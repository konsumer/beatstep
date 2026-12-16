#include "seq.h"

#include <stddef.h>
#include <string.h>

#define MODIFIERS ((1u << BUTTON_STOP) | (1u << BUTTON_SHIFT) | (1u << BUTTON_CHAN) | (1u << BUTTON_STORE) | (1u << BUTTON_RECALL))
#define HELD(s, b) ((s)->held & (1u << (b)))

static const uint8_t velocities[LEVELS] = {24, 44, 64, 84, 100, 112, 120, 127};
static const uint8_t hits[RATCHETS] = {1, 2, 3, 6};

int seq_velocity(int level) { return velocities[level]; }
int seq_hits(int ratchet) { return hits[ratchet]; }

int seq_level(const Song* g, int pattern, int track, int step) {
  return (g->levels[pattern][track][step / 2] >> (step % 2 * 4)) & 0x0F;
}

int seq_ratchet(const Song* g, int pattern, int track, int step) {
  return (g->ratchets[pattern][track][step / 4] >> (step % 4 * 2)) & 3;
}

static void set_level(Song* g, int track, int step, int level) {
  uint8_t* b = &g->levels[g->pattern][track][step / 2];
  int shift = step % 2 * 4;
  *b = (*b & ~(0x0F << shift)) | level << shift;
}

static void set_ratchet(Song* g, int track, int step, int ratchet) {
  uint8_t* b = &g->ratchets[g->pattern][track][step / 4];
  int shift = step % 4 * 2;
  *b = (*b & ~(3 << shift)) | ratchet << shift;
}

// back to a blank step: default velocity, no ratchet
static void reset_steps(Song* g, int pattern, int track) {
  memset(g->levels[pattern][track], DEFAULT_LEVEL * 0x11, sizeof(g->levels[pattern][track]));
  memset(g->ratchets[pattern][track], 0, sizeof(g->ratchets[pattern][track]));
}

static int clamp(int v, int low, int high) { return v < low ? low : v > high ? high
                                                                             : v; }

static void send(uint8_t a, uint8_t b, uint8_t c, int length) {
  uint8_t bytes[3] = {a, b, c};
  seq_out_midi(bytes, length);
}

static void realtime(Seq* s, uint8_t byte) {
  if (!s->external) {
    send(byte, 0, 0, 1);
  }
}

static void note_off(Seq* s, int track) {
  if (s->sounding & (1u << track)) {
    send(0x80 | s->sounding_channel, s->sounding_note[track], 0, 3);
    s->sounding &= ~(1u << track);
  }
}

static void notes_off(Seq* s) {
  for (int t = 0; t < TRACKS; t++) {
    note_off(s, t);
  }
}

static void note_on(Seq* s, int track, int velocity) {
  if (s->sounding && s->sounding_channel != s->song.channel) {
    notes_off(s);
  }
  note_off(s, track);
  s->sounding_channel = s->song.channel;
  s->sounding_note[track] = s->song.notes[track];
  send(0x90 | s->song.channel, s->song.notes[track], velocity, 3);
  s->sounding |= 1u << track;
}

// previews: play a step the way it plays, or a note, so you hear what you changed

static void preview_off(Seq* s) {
  Preview* p = &s->preview;
  if (p->on) {
    send(0x80 | s->song.channel, p->note, 0, 3);
    p->on = 0;
  }
}

static void preview_hit(Seq* s) {
  Preview* p = &s->preview;
  send(0x90 | s->song.channel, p->note, p->velocity, 3);
  p->on = 1;
  p->done++;
}

static void preview(Seq* s, int track, int velocity, int ratchet, uint32_t now) {
  Preview* p = &s->preview;
  preview_off(s);
  p->track = track;
  p->note = s->song.notes[track];
  p->velocity = velocity;
  p->hits = hits[ratchet];
  p->done = 0;
  p->start = now;
  p->interval = 15000 / s->song.bpm / p->hits;  // a step is 1/4 beat
  if (p->interval < 2) {
    p->interval = 2;
  }
  preview_hit(s);
}

static void preview_step(Seq* s, int step, uint32_t now) {
  const Song* g = &s->song;
  preview(s, g->track, velocities[seq_level(g, g->pattern, g->track, step)],
          seq_ratchet(g, g->pattern, g->track, step), now);
}

static void preview_poll(Seq* s, uint32_t now) {
  Preview* p = &s->preview;
  if (p->track < 0) {
    return;
  }
  uint32_t since = now - p->start;
  if (p->on && since >= (p->done - 1) * p->interval + p->interval / 2) {
    preview_off(s);
  }
  if (!p->on && p->done < p->hits && since >= p->done * p->interval) {
    preview_hit(s);
  }
  if (!p->on && p->done == p->hits) {
    p->track = -1;
  }
}

static void edited(Seq* s, uint32_t now) {
  s->dirty = 1;
  s->edited_at = now;
}

static void start(Seq* s) {
  if (!s->playing) {
    realtime(s, s->step == 0 && s->tick == 0 ? 0xFA : 0xFB);
    s->playing = 1;
  }
}

static void pause(Seq* s) {
  if (s->playing) {
    realtime(s, 0xFC);
  }
  s->playing = 0;
  notes_off(s);
  seq_out_gate(0);
}

static void rewind(Seq* s) {
  pause(s);
  s->step = 0;
  s->tick = 0;
}

// a 1/24 beat. A step is 6 ticks, and a ratchet hits every 6, 3, 2 or 1 of them, each note half as long.
static void advance(Seq* s) {
  if (!s->playing) {
    return;
  }
  const Song* g = &s->song;
  if (s->tick == 0) {
    notes_off(s);
    seq_out_gate(1);
  } else if (s->tick == GATE_TICKS) {
    seq_out_gate(0);
  }
  uint16_t bit = 1u << s->step;
  for (int t = 0; t < TRACKS; t++) {
    int every = TICKS_PER_STEP / hits[seq_ratchet(g, g->pattern, t, s->step)];
    int at = s->tick % every;
    if (at == 0 && (g->steps[g->pattern][t] & bit)) {
      note_on(s, t, velocities[seq_level(g, g->pattern, t, s->step)]);
    } else if (at == every / 2) {
      note_off(s, t);
    }
  }
  if (++s->tick == TICKS_PER_STEP) {
    s->tick = 0;
    s->step = (s->step + 1) % STEPS;
  }
}

void seq_init(Seq* s, const Song* song) {
  Song* g = &s->song;
  if (song && song != g) {
    *g = *song;
  }
  memset((uint8_t*)s + sizeof(Song), 0, sizeof(*s) - sizeof(Song));
  s->preview.track = -1;
  if (!song || g->bpm < MIN_BPM || g->bpm > MAX_BPM || g->channel > 15 || g->pattern >= PATTERNS ||
      g->track >= TRACKS) {
    memset(g, 0, sizeof(*g));
    g->bpm = 120;
    g->channel = 9;  // drums
    for (int p = 0; p < PATTERNS; p++) {
      for (int t = 0; t < TRACKS; t++) {
        reset_steps(g, p, t);
      }
    }
    for (int t = 0; t < TRACKS; t++) {
      g->notes[t] = FIRST_NOTE + t;
    }
  }
  for (int t = 0; t < TRACKS; t++) {
    if (g->notes[t] > 127) {
      g->notes[t] = FIRST_NOTE + t;
    }
  }
  for (int p = 0; p < PATTERNS; p++) {
    for (int t = 0; t < TRACKS; t++) {
      for (int i = 0; i < STEPS; i++) {
        if (seq_level(g, p, t, i) >= LEVELS) {
          reset_steps(g, p, t);
          break;
        }
      }
    }
  }
  seq_out_tempo(g->bpm);
}

void seq_pad(Seq* s, int pad, int velocity, uint32_t now) {
  Song* g = &s->song;
  s->pads_down |= 1u << pad;
  if (s->held & MODIFIERS) {
    s->used_held = 1;
  }
  if (HELD(s, BUTTON_STOP)) {
    g->track = pad;
  } else if (HELD(s, BUTTON_SHIFT)) {
    g->pattern = pad;
  } else if (HELD(s, BUTTON_CHAN)) {
    notes_off(s);
    preview_off(s);
    g->channel = pad;
    edited(s, now);
  } else if (HELD(s, BUTTON_STORE)) {
    memcpy(g->steps[pad], g->steps[g->pattern], sizeof(g->steps[pad]));
    memcpy(g->levels[pad], g->levels[g->pattern], sizeof(g->levels[pad]));
    memcpy(g->ratchets[pad], g->ratchets[g->pattern], sizeof(g->ratchets[pad]));
    g->pattern = pad;
    edited(s, now);
  } else if (HELD(s, BUTTON_RECALL)) {
    g->steps[g->pattern][pad] = 0;
    reset_steps(g, g->pattern, pad);
    edited(s, now);
  } else if (s->live) {
    send(0x90 | g->channel, g->notes[pad], velocity, 3);
    s->previewing |= 1u << pad;
    s->previewing_note[pad] = g->notes[pad];
  } else {
    uint16_t* steps = &g->steps[g->pattern][g->track];
    *steps ^= 1u << pad;
    edited(s, now);
    if (*steps & (1u << pad)) {
      preview_step(s, pad, now);
    } else {
      // a step that's off is blank: it comes back with the default velocity and no ratchet
      set_level(g, g->track, pad, DEFAULT_LEVEL);
      set_ratchet(g, g->track, pad, 0);
    }
  }
}

void seq_pad_release(Seq* s, int pad) {
  uint16_t bit = 1u << pad;
  s->pads_down &= ~bit;
  if (s->previewing & bit) {
    s->previewing &= ~bit;
    send(0x80 | s->song.channel, s->previewing_note[pad], 0, 3);
  }
}

void seq_button(Seq* s, int button, int down) {
  uint8_t bit = 1u << button;
  if (!down) {
    s->held &= ~bit;
    // STOP on its own stops and goes back to the start
    if (button == BUTTON_STOP && !s->used_held) {
      rewind(s);
    }
    if (!(s->held & MODIFIERS)) {
      s->used_held = 0;
    }
    return;
  }
  s->held |= bit;
  if (button == BUTTON_PLAY) {
    if (s->playing) {
      pause(s);
    } else {
      start(s);
    }
  } else if (button == BUTTON_SYNC) {
    pause(s);
    s->external = !s->external;
  } else if (button == BUTTON_MODE) {
    s->live = !s->live;
  }
}

// how far a click goes: further when turned quickly
static int accelerate(Turn* t, uint32_t now) {
  uint32_t since = now - t->at;
  int step = !t->turned ? 1 : since < 60 ? 5
                          : since < 150  ? 2
                                         : 1;
  t->at = now;
  t->turned = 1;
  return step;
}

static void rate(Seq* s, int delta, uint32_t now) {
  Song* g = &s->song;
  int bpm = clamp(g->bpm + delta * accelerate(&s->rate_turn, now), MIN_BPM, MAX_BPM);
  if (bpm != g->bpm) {
    g->bpm = bpm;
    seq_out_tempo(bpm);
    edited(s, now);
  }
}

// CNTRL mode: a knob is a CC, to play effects live
static void cc(Seq* s, int knob, int delta, uint32_t now) {
  int v = clamp(s->cc[knob] + delta * accelerate(&s->cc_turn[knob], now), 0, 127);
  if (v != s->cc[knob]) {
    s->cc[knob] = v;
    send(0xB0 | s->song.channel, FIRST_CC + knob, v, 3);
  }
}

// knob n is for pad n: the step's velocity, SHIFT + knob its ratchet, STOP + knob track n's note. In CNTRL mode,
// it's a CC.
void seq_knob(Seq* s, int knob, int delta, uint32_t now) {
  Song* g = &s->song;
  if (knob == KNOB_RATE) {
    rate(s, delta, now);
    return;
  }
  if (knob < 0 || knob >= TRACKS) {
    return;
  }
  if (HELD(s, BUTTON_STOP)) {
    s->used_held = 1;
    int note = clamp(g->notes[knob] + delta, 0, 127);
    if (note != g->notes[knob]) {
      note_off(s, knob);
      g->notes[knob] = note;
      edited(s, now);
    }
    preview(s, knob, velocities[DEFAULT_LEVEL], 0, now);
  } else if (HELD(s, BUTTON_SHIFT)) {
    s->used_held = 1;
    int ratchet = clamp(seq_ratchet(g, g->pattern, g->track, knob) + delta, 0, RATCHETS - 1);
    set_ratchet(g, g->track, knob, ratchet);
    edited(s, now);
    preview_step(s, knob, now);
  } else if (!(s->held & MODIFIERS) && s->live) {
    cc(s, knob, delta, now);
  } else if (!(s->held & MODIFIERS)) {
    int level = clamp(seq_level(g, g->pattern, g->track, knob) + delta, 0, LEVELS - 1);
    set_level(g, g->track, knob, level);
    edited(s, now);
    preview_step(s, knob, now);
  }
}

void seq_track_get(const Seq* s, int pattern, int track, uint8_t* bytes) {
  const Song* g = &s->song;
  bytes[0] = g->notes[track];
  bytes[1] = g->steps[pattern][track] & 0xFF;
  bytes[2] = g->steps[pattern][track] >> 8;
  memcpy(bytes + 3, g->levels[pattern][track], sizeof(g->levels[pattern][track]));
  memcpy(bytes + 11, g->ratchets[pattern][track], sizeof(g->ratchets[pattern][track]));
}

void seq_track_set(Seq* s, int pattern, int track, const uint8_t* bytes, uint32_t now) {
  Song* g = &s->song;
  if (bytes[0] > 127) {
    return;
  }
  for (int i = 0; i < 8; i++) {
    if ((bytes[3 + i] & 0x0F) >= LEVELS || (bytes[3 + i] >> 4) >= LEVELS) {
      return;
    }
  }
  if (bytes[0] != g->notes[track]) {
    note_off(s, track);
    g->notes[track] = bytes[0];
  }
  g->steps[pattern][track] = bytes[1] | bytes[2] << 8;
  memcpy(g->levels[pattern][track], bytes + 3, sizeof(g->levels[pattern][track]));
  memcpy(g->ratchets[pattern][track], bytes + 11, sizeof(g->ratchets[pattern][track]));
  edited(s, now);
}

void seq_clock(Seq* s) {
  if (s->external) {
    return;
  }
  send(0xF8, 0, 0, 1);
  advance(s);
}

void seq_realtime(Seq* s, uint8_t byte) {
  if (!s->external) {
    return;
  }
  if (byte == 0xF8) {
    advance(s);
  } else if (byte == 0xFA) {
    rewind(s);
    s->playing = 1;
  } else if (byte == 0xFB) {
    s->playing = 1;
  } else if (byte == 0xFC) {
    pause(s);
  }
}

void seq_poll(Seq* s, uint32_t now) {
  preview_poll(s, now);
  // saving stops the CPU for a moment, so it waits until it's stopped
  if (s->dirty && !s->playing && now - s->edited_at >= SAVE_DELAY_MS) {
    s->dirty = 0;
    seq_out_save(&s->song);
  }
}

void seq_leds(const Seq* s, Leds* leds) {
  const Song* g = &s->song;
  memset(leds, 0, sizeof(*leds));
  uint16_t playhead = 0;
  if (s->playing) {
    // a step with a ratchet flickers with its hits
    int every = TICKS_PER_STEP / hits[seq_ratchet(g, g->pattern, g->track, s->step)];
    int on = (g->steps[g->pattern][g->track] >> s->step) & 1;
    int lit = every == 1 ? !(s->tick & 1) : s->tick % every < every / 2;
    if (!on || every == TICKS_PER_STEP || lit) {
      playhead = 1u << s->step;
    }
  }
  if (HELD(s, BUTTON_STOP)) {
    leds->blue = 1u << g->track;
  } else if (HELD(s, BUTTON_SHIFT) || HELD(s, BUTTON_STORE)) {
    leds->blue = 1u << g->pattern;
  } else if (HELD(s, BUTTON_CHAN)) {
    leds->blue = 1u << g->channel;
  } else if (HELD(s, BUTTON_RECALL)) {
    for (int t = 0; t < TRACKS; t++) {
      if (g->steps[g->pattern][t]) {
        leds->red |= 1u << t;
      }
    }
  } else if (s->live) {
    leds->red = s->pads_down;
    leds->blue = playhead;
  } else {
    // a step that's on is red, the playhead is blue (so both is pink)
    leds->red = g->steps[g->pattern][g->track];
    leds->blue = playhead;
  }
  leds->buttons = s->held & ((1u << BUTTON_SHIFT) | (1u << BUTTON_CHAN) | (1u << BUTTON_STORE) | (1u << BUTTON_RECALL));
  if (s->playing) {
    leds->buttons |= 1u << BUTTON_PLAY;
  }
  if (s->external) {
    leds->buttons |= 1u << BUTTON_SYNC;
  }
  leds->mode_red = s->live;
  leds->mode_blue = !s->live;
}
