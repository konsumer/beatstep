// 16 pattern x 16 track x 16 step drum sequencer, running on the BeatStep itself.
//
// It replaces what SEQ mode plays and shows. The clock is still stock, so PLAY, STOP, tempo, swing, gate,
// EXT SYNC, and the SHIFT + pad options all do what they did before. CNTRL mode is all stock.
//
// - pad: toggle a step of the current track
// - CHAN + pad: select a track
// - RECALL + pad: select a pattern
// - STORE + pad: copy the current pattern there, and select it
//
// Everything here runs in the stock main loop (never in an interrupt), see sequencer.ld for how it's called.

#include <stdint.h>

#define PATTERNS 16
#define TRACKS 16
#define STEPS 16

// track 1 is C1: kick, in the same drum mapping that `beatstep seq` uses
#define FIRST_NOTE 0x24
#define VELOCITY 0x64

#define RED 0
#define BLUE 2

#define MODE_SEQ 1

// which buttons are held, as the stock firmware passes them to its pad handler
#define HELD_SHIFT 1
#define HELD_STORE 2
#define HELD_RECALL 4
#define HELD_CHAN 8

// the stock firmware counts 5 of these as 1ms
#define TICKS_PER_MS 5
#define PREVIEW_TICKS (50 * TICKS_PER_MS)
#define SAVE_TICKS (2000 * TICKS_PER_MS)

// events in the stock step clock
#define ON_STEP 1
#define ON_GATE_END 2

typedef uint16_t Song[PATTERNS][TRACKS];  // a bit per step

// in the stock firmware, see sequencer.ld
extern void fw_seq_init(void);
extern void fw_clock_callback(int event, int (*callback)(int step));
extern int fw_play_order(int step);
extern void fw_show_step(int step);
extern int fw_is_playing(void);
extern int fw_seq_channel(void);
extern void fw_seq_pad(int pad, int held);
extern void fw_show_channel(void);
extern void fw_blink(void);
extern void fw_events(void);
extern void fw_pads_off(int lit);
extern void fw_led_set(int led, int color, int on);
extern void fw_midi_send(const uint8_t* events, int bytes);
extern int fw_flash_save(uint32_t address);
extern const uint32_t fw_mode;
extern const volatile uint32_t fw_ticks;
extern uint16_t fw_flash_buffer[PATTERNS * TRACKS];
extern const uint16_t fw_song_flash[PATTERNS * TRACKS];

// nothing sets this up but seq_init
static struct {
  Song song;
  uint32_t edited_at;
  uint32_t preview_at;
  uint16_t sounding;  // a bit per track
  uint8_t channel;    // that they are sounding on
  uint8_t pattern;
  uint8_t track;
  uint8_t dirty;
} seq;

static void send_note(int status, int track, int velocity) {
  uint8_t event[4] = {status >> 4, status | seq.channel, FIRST_NOTE + track, velocity};
  fw_midi_send(event, sizeof(event));
}

static void notes_off(void) {
  for (int t = 0; t < TRACKS; t++) {
    if (seq.sounding & (1 << t)) {
      send_note(0x80, t, 0);
    }
  }
  seq.sounding = 0;
}

static void note_on(int track) {
  int channel = fw_seq_channel() & 0x0F;
  if (channel != seq.channel) {
    notes_off();
    seq.channel = channel;
  }
  send_note(0x90, track, VELOCITY);
  seq.sounding |= 1 << track;
}

static void edited(void) {
  seq.dirty = 1;
  seq.edited_at = fw_ticks;
}

static void show_only(int pad) {
  fw_pads_off(0);
  fw_led_set(pad, BLUE, 1);
}

// the stock clock calls this at the start of every step, and with -1 when it stops
static int on_step(int step) {
  notes_off();
  if (step < 0) {
    fw_show_step(-1);
    return 0;
  }
  step = fw_play_order(step);
  for (int t = 0; t < TRACKS; t++) {
    if (seq.song[seq.pattern][t] & (1 << step)) {
      note_on(t);
    }
  }
  fw_show_step(step);
  return 0;
}

static int on_gate_end(int step) {
  (void)step;
  notes_off();
  return 0;
}

// at startup
void seq_init(void) {
  fw_seq_init();

  // blank flash is all 1s, treat that as an empty song
  uint32_t blank = 1;
  for (int i = 0; i < PATTERNS * TRACKS; i++) {
    blank &= fw_song_flash[i] == 0xFFFF;
  }
  for (int i = 0; i < PATTERNS * TRACKS; i++) {
    seq.song[0][i] = blank ? 0 : fw_song_flash[i];
  }
  seq.edited_at = 0;
  seq.preview_at = 0;
  seq.sounding = 0;
  seq.channel = 0;
  seq.pattern = 0;
  seq.track = 0;
  seq.dirty = 0;

  fw_clock_callback(ON_STEP, on_step);
  fw_clock_callback(ON_GATE_END, on_gate_end);
}

// a pad was pressed in SEQ mode
void seq_pad(int pad, int held) {
  if (held & HELD_SHIFT) {
    fw_seq_pad(pad, held);
  } else if (held & HELD_CHAN) {
    seq.track = pad;
    show_only(pad);
  } else if (held & HELD_RECALL) {
    seq.pattern = pad;
    show_only(pad);
  } else if (held & HELD_STORE) {
    for (int t = 0; t < TRACKS; t++) {
      seq.song[pad][t] = seq.song[seq.pattern][t];
    }
    seq.pattern = pad;
    edited();
    show_only(pad);
  } else {
    uint16_t* steps = &seq.song[seq.pattern][seq.track];
    *steps ^= 1 << pad;
    int on = (*steps >> pad) & 1;
    edited();
    fw_led_set(pad, BLUE, on);
    if (on && !fw_is_playing()) {
      notes_off();
      note_on(seq.track);
      seq.preview_at = fw_ticks;
    }
  }
}

// is this step lit? Called for each pad, when the stock firmware redraws them in SEQ mode
int seq_step_lit(int step) {
  return (seq.song[seq.pattern][seq.track] >> step) & 1;
}

// CHAN was pressed
void seq_show_track(void) {
  if (fw_mode == MODE_SEQ) {
    show_only(seq.track);
  } else {
    fw_show_channel();
  }
}

// STORE or RECALL was pressed
void seq_show_pattern(int lit) {
  if (fw_mode == MODE_SEQ) {
    show_only(seq.pattern);
  } else {
    fw_pads_off(lit);
  }
}

// blinks the channel or memory number while CHAN, STORE or RECALL is held
void seq_blink(void) {
  if (fw_mode != MODE_SEQ) {
    fw_blink();
  }
}

// a knob was turned in SEQ mode: stock changes a step's pitch, and these steps don't have one
void seq_knob(int knob, int direction) {
  (void)knob;
  (void)direction;
}

static void save(void) {
  seq.dirty = 0;
  int same = 1;
  for (int i = 0; i < PATTERNS * TRACKS; i++) {
    fw_flash_buffer[i] = seq.song[0][i];
    same &= fw_song_flash[i] == seq.song[0][i];
  }
  // light every pad red if it didn't work, until they are next redrawn
  if (!same && !fw_flash_save((uint32_t)fw_song_flash)) {
    for (int i = 0; i < STEPS; i++) {
      fw_led_set(i, RED, 1);
    }
  }
}

// every time around the main loop
void seq_loop(void) {
  fw_events();
  if (fw_is_playing()) {
    return;
  }
  if (seq.sounding && fw_ticks - seq.preview_at > PREVIEW_TICKS) {
    notes_off();
  }
  // saving stops everything for a moment, and wears out the flash, so wait for a pause
  if (seq.dirty && fw_ticks - seq.edited_at > SAVE_TICKS) {
    save();
  }
}
