#ifndef GDW_CNDI_H
#define GDW_CNDI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CNDISource {
    char *name;
    char *url;
} CNDISource;

typedef struct CNDIAudioFrameInfo {
    const float *data;
    int channel_stride_in_bytes;
    int sample_rate;
    int channels;
    int samples;
    int64_t timestamp;
} CNDIAudioFrameInfo;

typedef struct CNDIVideoFrameInfo {
    const uint8_t *data;
    int xres;
    int yres;
    int line_stride_in_bytes;
    int fourCC;
    int frame_rate_n;
    int frame_rate_d;
    float aspect_ratio;
    int64_t timestamp;
} CNDIVideoFrameInfo;

int cndi_initialize(void);
void cndi_shutdown(void);

void *cndi_find_open(void);
int cndi_find_poll(void *finder, CNDISource **sources, int *count, int timeout_ms);
void cndi_find_close(void *finder);
void cndi_free_sources(CNDISource *sources, int count);

void *cndi_send_open(const char *name);
void cndi_send_frame(void *sender, const uint8_t *data, int xres, int yres, int stride,
                     int fps_n, int fps_d, int64_t timecode);
void cndi_send_frame_uyvy_async(void *sender, const uint8_t *data, int xres, int yres, int stride,
                                int fps_n, int fps_d, int64_t timecode);
void cndi_send_audio(void *sender, const float *interleaved, int sample_rate, int channels, int samples);
int cndi_send_connections(void *sender, int timeout_ms);
const char *cndi_send_name(void *sender);
void cndi_send_close(void *sender);

void *cndi_recv_open(const char *name, const char *url);
/* Returns 1 for focused video, 2 for non-focused video, 0 for no frame / other, -1 on error. */
int cndi_recv_capture(void *recv, CNDIVideoFrameInfo *out, int timeout_ms);
/* Returns 1 for focused video, 3 for audio, 2 for non-focused video, 0 for no frame / other, -1 on error. */
int cndi_recv_capture_full(void *recv, CNDIVideoFrameInfo *video, CNDIAudioFrameInfo *audio, int timeout_ms);
void cndi_recv_free_video(void *recv, const uint8_t *data);
void cndi_recv_free_audio(void *recv, const float *data);
void cndi_recv_close(void *recv);

#ifdef __cplusplus
}
#endif

#endif
