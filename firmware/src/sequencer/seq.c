#include "seq.h"

#include <string.h>

#define MODIFIERS ((1u << BUTTON_STOP) | (1u << BUTTON_SHIFT) | (1u << BUTTON_CHAN) | (1u << BUTTON_STORE) | (1u << BUTTON_RECALL))
#define HELD(s, b) ((s)->held & (1u << (b)))

static void send(uint8_t a, uint8_t b, uint8_t c, int length) {
  uint8_t bytes[3] = {a, b, c};
  seq_out_midi(bytes, length);
}

static void realtime(Seq* s, uint8_t byte) {
  if (!s->external) {
    send(byte, 0, 0, 1);
  }
}

static void notes_off(Seq* s) {
  for (int t = 0; t < TRACKS; t++) {
    if (s->sounding & (1u << t)) {
      send(0x80 | s->sounding_channel, FIRST_NOTE + t, 0, 3);
    }
  }
  s->sounding = 0;
}

static void note_on(Seq* s, int track) {
  if (s->sounding && s->sounding_channel != s->song.channel) {
    notes_off(s);
  }
  s->sounding_channel = s->song.channel;
  send(0x90 | s->song.channel, FIRST_NOTE + track, s->song.velocity[track], 3);
  s->sounding |= 1u << track;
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

// a 1/24 beat
static void advance(Seq* s) {
  if (!s->playing) {
    return;
  }
  if (s->tick == 0) {
    notes_off(s);
    uint16_t bit = 1u << s->step;
    for (int t = 0; t < TRACKS; t++) {
      if (s->song.steps[s->song.pattern][t] & bit) {
        note_on(s, t);
      }
    }
    seq_out_gate(1);
  } else if (s->tick == GATE_TICKS) {
    notes_off(s);
    seq_out_gate(0);
  }
  if (++s->tick == TICKS_PER_STEP) {
    s->tick = 0;
    s->step = (s->step + 1) % STEPS;
  }
}

void seq_init(Seq* s, const Song* song) {
  memset(s, 0, sizeof(*s));
  if (song) {
    s->song = *song;
  }
  Song* g = &s->song;
  if (!song || g->bpm < MIN_BPM || g->bpm > MAX_BPM || g->channel > 15 || g->pattern >= PATTERNS || g->track >= TRACKS) {
    memset(g, 0, sizeof(*g));
    g->bpm = 120;
    g->channel = 9;  // drums
    for (int t = 0; t < TRACKS; t++) {
      g->velocity[t] = 100;
    }
  }
  for (int t = 0; t < TRACKS; t++) {
    if (g->velocity[t] < 1 || g->velocity[t] > 127) {
      g->velocity[t] = 100;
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
    g->channel = pad;
    edited(s, now);
  } else if (HELD(s, BUTTON_STORE)) {
    memcpy(g->steps[pad], g->steps[g->pattern], sizeof(g->steps[pad]));
    g->pattern = pad;
    edited(s, now);
  } else if (HELD(s, BUTTON_RECALL)) {
    g->steps[g->pattern][pad] = 0;
    edited(s, now);
  } else if (s->live) {
    send(0x90 | g->channel, FIRST_NOTE + pad, velocity, 3);
    s->previewing |= 1u << pad;
  } else {
    uint16_t* steps = &g->steps[g->pattern][g->track];
    *steps ^= 1u << pad;
    edited(s, now);
    if (*steps & (1u << pad)) {
      send(0x90 | g->channel, FIRST_NOTE + g->track, velocity, 3);
      s->previewing |= 1u << pad;
    }
  }
}

void seq_pad_release(Seq* s, int pad) {
  uint16_t bit = 1u << pad;
  s->pads_down &= ~bit;
  if (s->previewing & bit) {
    s->previewing &= ~bit;
    send(0x80 | s->song.channel, FIRST_NOTE + (s->live ? pad : s->song.track), 0, 3);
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

void seq_knob(Seq* s, int knob, int delta, uint32_t now) {
  Song* g = &s->song;
  if (knob == KNOB_RATE) {
    // faster when turned quickly
    uint32_t since = now - s->rate_at;
    int step = !s->rate_turned ? 1 : since < 60 ? 5
                                 : since < 150  ? 2
                                                : 1;
    s->rate_at = now;
    s->rate_turned = 1;
    int bpm = g->bpm + delta * step;
    bpm = bpm < MIN_BPM ? MIN_BPM : bpm > MAX_BPM ? MAX_BPM
                                                  : bpm;
    if (bpm != g->bpm) {
      g->bpm = bpm;
      seq_out_tempo(bpm);
      edited(s, now);
    }
  } else if (knob >= 0 && knob < TRACKS) {
    int v = g->velocity[knob] + delta * 4;
    v = v < 1 ? 1 : v > 127 ? 127
                            : v;
    if (v != g->velocity[knob]) {
      g->velocity[knob] = v;
      edited(s, now);
    }
  }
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
  // saving stops the CPU for a moment, so it waits until it's stopped
  if (s->dirty && !s->playing && now - s->edited_at >= SAVE_DELAY_MS) {
    s->dirty = 0;
    seq_out_save(&s->song);
  }
}

void seq_leds(const Seq* s, Leds* leds) {
  const Song* g = &s->song;
  memset(leds, 0, sizeof(*leds));
  uint16_t playhead = s->playing ? 1u << s->step : 0;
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
