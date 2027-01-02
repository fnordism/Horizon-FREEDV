#pragma once
#include <stdint.h>

#ifdef _WIN32
#ifdef HORIZON_NBTV_BUILD
#define HNBTV_API __declspec(dllexport)
#else
#define HNBTV_API __declspec(dllimport)
#endif
#else
#define HNBTV_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum { HNBTV_RATE = 48000, HNBTV_BLOCK = 1920, HNBTV_WIDTH = 96, HNBTV_HEIGHT = 72,
       HNBTV_HQ_WIDTH = 192, HNBTV_HQ_HEIGHT = 144, HNBTV_MAX_WIDTH = 288, HNBTV_MAX_HEIGHT = 216,
       HNBTV_MAX_RGB = HNBTV_MAX_WIDTH * HNBTV_MAX_HEIGHT * 3 };
typedef enum { HNBTV_FAST, HNBTV_HIGH, HNBTV_MAX_DETAIL } hnbtv_picture_quality;

typedef struct hnbtv_tx hnbtv_tx;
typedef struct hnbtv_rx hnbtv_rx;
typedef struct {
    int width, height;
    int groups_received, groups_total;
    char callsign[10];
    uint8_t rgb[HNBTV_MAX_RGB];
} hnbtv_image;
typedef struct {
    int synced, overs;
    float snr;
} hnbtv_status;

// All audio is 48 kHz, mono, normalized float PCM.
HNBTV_API hnbtv_tx* hnbtv_tx_create(const wchar_t* models);
HNBTV_API hnbtv_tx* hnbtv_tx_create_for_picture(const wchar_t* models, hnbtv_picture_quality quality);
HNBTV_API void hnbtv_tx_destroy(hnbtv_tx* tx);
HNBTV_API void hnbtv_tx_reset(hnbtv_tx* tx);
HNBTV_API void hnbtv_tx_set_aux(hnbtv_tx* tx, float (*source)(void*), void* context);
HNBTV_API int hnbtv_picture_capacity(hnbtv_tx* tx);
HNBTV_API int hnbtv_encode_picture(hnbtv_tx* tx, const uint8_t* rgb, const char* call, float* pcm, int capacity);
HNBTV_API void hnbtv_encode_voice(hnbtv_tx* tx, const float* pcm, int count);
HNBTV_API void hnbtv_end_voice(hnbtv_tx* tx);
HNBTV_API int hnbtv_read_voice_signal(hnbtv_tx* tx, float* pcm, int capacity);

HNBTV_API hnbtv_rx* hnbtv_rx_create(const wchar_t* models, int picture);
HNBTV_API void hnbtv_rx_destroy(hnbtv_rx* rx);
HNBTV_API void hnbtv_rx_reset(hnbtv_rx* rx);
HNBTV_API void hnbtv_rx_set_aux(hnbtv_rx* rx, void (*sink)(void*, float, int), void* context);
HNBTV_API void hnbtv_decode_signal(hnbtv_rx* rx, const float* pcm, int count);
HNBTV_API void hnbtv_end_picture_rx(hnbtv_rx* rx);
HNBTV_API int hnbtv_read_speech(hnbtv_rx* rx, float* pcm, int capacity);
HNBTV_API int hnbtv_read_picture(hnbtv_rx* rx, hnbtv_image* image);
HNBTV_API hnbtv_status hnbtv_get_status(hnbtv_rx* rx);

#ifdef __cplusplus
}
#endif
