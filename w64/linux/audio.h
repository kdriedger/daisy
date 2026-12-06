/* One SDL audio device underneath winmm and DirectSound.
 *
 * Windows gives a program two ways to make sound: waveOut, where it hands over buffers that are
 * played and finished, and DirectSound, where it owns a block of memory a mixer reads from while
 * the cursor moves. Both end up here: streamed PCM is converted to the device format and queued in
 * a ring (so waveOut's header can be marked done the moment its bytes are copied, which is safe
 * precisely because the copy happened), and DirectSound registers a tap that the device callback
 * calls to mix its playing buffers at their own cursors.
 *
 * The device is opened with the format of the first request - a sound card would have to pick one
 * anyway - and anything else is sample-rate converted by SDL. With the same format and a single
 * source at unity gain the path is a memcpy and the samples are bit-exact, which is what e3 checks.
 */
#pragma once
#include <stdint.h>

int au_open(const uint8_t *wfx);                                   /* 0 ok; first call opens the device */
int au_append(const void *data, uint32_t len, const uint8_t *wfx); /* convert to the device format and queue */
void au_tap(void (*fn)(int16_t *, int));                           /* DirectSound mixes in the device callback */
uint64_t au_played_frames(void);                                   /* frames the device has consumed */
uint64_t au_queued_frames(void);                                   /* frames ever written into the ring */
int au_rate(void), au_channels(void), au_bytes_per_frame(void);
const uint8_t *au_wfx(void);
