/* ENGINE/MUSIC.PCM from ENGINE/MUSIC.FLX (musicpcm.c). */
#ifndef MUSICPCM_H
#define MUSICPCM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MUSIC_PCM_RATE 12517    /* the TT's DMA sound rate (the Falcon's 12292 plays it stepped) */

/* The whole of MUSIC.PCM, in *result (malloc'd): its length, or -1 (not the engine's music). */
long music_pcm(const uint8_t *flx, long size, uint8_t **result);

#ifdef __cplusplus
}
#endif

#endif
