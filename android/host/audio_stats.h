/* Producer-side diagnostics; never called from an audio callback. */
#ifndef BIOSHOCK_AUDIO_STATS_H
#define BIOSHOCK_AUDIO_STATS_H
#include <stdint.h>
void void_audio_log_fmod_stats(uint32_t voices, uint32_t slots, uint32_t streaming_voices,
                              uint32_t mix_buffers, uint64_t read_errors, uint64_t frames);
#endif
