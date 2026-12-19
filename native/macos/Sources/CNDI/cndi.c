#include "cndi.h"

#include <stdlib.h>
#include <string.h>

#include "Processing.NDI.Lib.h"

static char *dup_string(const char *value) {
    if (!value) return NULL;
    size_t len = strlen(value) + 1;
    char *out = (char *)malloc(len);
    if (out) memcpy(out, value, len);
    return out;
}

int cndi_initialize(void) {
    return NDIlib_initialize() ? 1 : 0;
}

void cndi_shutdown(void) {
    NDIlib_destroy();
}

void *cndi_find_open(void) {
    NDIlib_find_create_t settings;
    memset(&settings, 0, sizeof(settings));
    settings.show_local_sources = false;
    return (void *)NDIlib_find_create_v2(&settings);
}

int cndi_find_poll(void *finder, CNDISource **sources, int *count, int timeout_ms) {
    if (!finder || !sources || !count) return 0;
    *sources = NULL;
    *count = 0;
    NDIlib_find_wait_for_sources((NDIlib_find_instance_t)finder, (uint32_t)timeout_ms);
    uint32_t no_sources = 0;
    const NDIlib_source_t *found = NDIlib_find_get_current_sources((NDIlib_find_instance_t)finder, &no_sources);
    if (!found || no_sources == 0) return 0;
    CNDISource *out = (CNDISource *)calloc(no_sources, sizeof(CNDISource));
    if (!out) return 0;
    for (uint32_t i = 0; i < no_sources; i++) {
        out[i].name = dup_string(found[i].p_ndi_name ? found[i].p_ndi_name : "");
        out[i].url = dup_string(found[i].p_url_address ? found[i].p_url_address : "");
    }
    *sources = out;
    *count = (int)no_sources;
    return 1;
}

void cndi_find_close(void *finder) {
    if (finder) NDIlib_find_destroy((NDIlib_find_instance_t)finder);
}

void cndi_free_sources(CNDISource *sources, int count) {
    if (!sources) return;
    for (int i = 0; i < count; i++) {
        free(sources[i].name);
        free(sources[i].url);
    }
    free(sources);
}

void *cndi_send_open(const char *name) {
    NDIlib_send_create_t settings;
    memset(&settings, 0, sizeof(settings));
    settings.p_ndi_name = name;
    settings.p_groups = NULL;
    settings.clock_video = true;
    settings.clock_audio = true;
    return (void *)NDIlib_send_create(&settings);
}

const char *cndi_send_name(void *sender) {
    if (!sender) return NULL;
    const NDIlib_source_t *source = NDIlib_send_get_source_name((NDIlib_send_instance_t)sender);
    return source ? source->p_ndi_name : NULL;
}

void cndi_send_frame(void *sender, const uint8_t *data, int xres, int yres, int stride,
                     int fps_n, int fps_d, int64_t timecode) {
    if (!sender || !data || xres <= 0 || yres <= 0) return;
    NDIlib_video_frame_v2_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.xres = xres;
    frame.yres = yres;
    frame.FourCC = NDIlib_FourCC_video_type_BGRA;
    frame.frame_rate_N = fps_n;
    frame.frame_rate_D = fps_d;
    frame.picture_aspect_ratio = (float)xres / (float)yres;
    frame.frame_format_type = NDIlib_frame_format_type_progressive;
    frame.timecode = timecode;
    frame.p_data = (uint8_t *)data;
    frame.line_stride_in_bytes = stride > 0 ? stride : xres * 4;
    frame.p_metadata = NULL;
    frame.timestamp = 0;
    NDIlib_send_send_video_v2((NDIlib_send_instance_t)sender, &frame);
}

void cndi_send_frame_uyvy_async(void *sender, const uint8_t *data, int xres, int yres, int stride,
                                int fps_n, int fps_d, int64_t timecode) {
    if (!sender || !data || xres <= 0 || yres <= 0) return;
    NDIlib_video_frame_v2_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.xres = xres;
    frame.yres = yres;
    frame.FourCC = NDIlib_FourCC_video_type_UYVY;
    frame.frame_rate_N = fps_n;
    frame.frame_rate_D = fps_d;
    frame.picture_aspect_ratio = (float)xres / (float)yres;
    frame.frame_format_type = NDIlib_frame_format_type_progressive;
    frame.timecode = timecode;
    frame.p_data = (uint8_t *)data;
    frame.line_stride_in_bytes = stride > 0 ? stride : ((xres + 1) / 2) * 4;
    frame.p_metadata = NULL;
    frame.timestamp = 0;
    NDIlib_send_send_video_async_v2((NDIlib_send_instance_t)sender, &frame);
}

void cndi_send_audio(void *sender, const float *interleaved, int sample_rate, int channels, int samples) {
    if (!sender || !interleaved || sample_rate <= 0 || channels <= 0 || samples <= 0) return;
    size_t total = (size_t)channels * (size_t)samples;
    float *planar = (float *)malloc(total * sizeof(float));
    if (!planar) return;
    for (int ch = 0; ch < channels; ch++) {
        for (int i = 0; i < samples; i++) {
            planar[(size_t)ch * samples + i] = interleaved[(size_t)i * channels + ch];
        }
    }
    NDIlib_audio_frame_v2_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.sample_rate = sample_rate;
    frame.no_channels = channels;
    frame.no_samples = samples;
    frame.timecode = NDIlib_send_timecode_synthesize;
    frame.p_data = planar;
    frame.channel_stride_in_bytes = samples * (int)sizeof(float);
    frame.p_metadata = NULL;
    frame.timestamp = 0;
    NDIlib_send_send_audio_v2((NDIlib_send_instance_t)sender, &frame);
    free(planar);
}

int cndi_send_connections(void *sender, int timeout_ms) {
    if (!sender) return 0;
    return NDIlib_send_get_no_connections((NDIlib_send_instance_t)sender, (uint32_t)timeout_ms);
}

void cndi_send_close(void *sender) {
    if (!sender) return;
    NDIlib_send_destroy((NDIlib_send_instance_t)sender);
}

void *cndi_recv_open(const char *name, const char *url) {
    NDIlib_recv_create_v3_t settings;
    memset(&settings, 0, sizeof(settings));
    settings.source_to_connect_to.p_ndi_name = name;
    settings.source_to_connect_to.p_url_address = url;
    settings.color_format = NDIlib_recv_color_format_BGRX_BGRA;
    settings.bandwidth = NDIlib_recv_bandwidth_highest;
    settings.allow_video_fields = false;
    settings.p_ndi_recv_name = "GDW Mirror Visitor";
    return (void *)NDIlib_recv_create_v3(&settings);
}

int cndi_recv_capture(void *recv, CNDIVideoFrameInfo *out, int timeout_ms) {
    if (!recv || !out) return -1;
    NDIlib_video_frame_v2_t video;
    NDIlib_audio_frame_v2_t audio;
    NDIlib_metadata_frame_t metadata;
    memset(&video, 0, sizeof(video));
    memset(&audio, 0, sizeof(audio));
    memset(&metadata, 0, sizeof(metadata));
    NDIlib_frame_type_e type = NDIlib_recv_capture_v2((NDIlib_recv_instance_t)recv, &video, &audio, &metadata,
                                                       (uint32_t)timeout_ms);
    if (type == NDIlib_frame_type_video) {
        out->data = video.p_data;
        out->xres = video.xres;
        out->yres = video.yres;
        out->line_stride_in_bytes = video.line_stride_in_bytes;
        out->fourCC = (int)video.FourCC;
        out->frame_rate_n = video.frame_rate_N;
        out->frame_rate_d = video.frame_rate_D;
        out->aspect_ratio = video.picture_aspect_ratio;
        out->timestamp = video.timestamp;
        return (video.frame_format_type & NDIlib_frame_format_type_interleaved) ? 2 : 1;
    }
    if (type == NDIlib_frame_type_audio) {
        NDIlib_recv_free_audio_v2((NDIlib_recv_instance_t)recv, &audio);
        return 0;
    }
    if (type == NDIlib_frame_type_metadata) {
        NDIlib_recv_free_metadata((NDIlib_recv_instance_t)recv, &metadata);
        return 0;
    }
    if (type == NDIlib_frame_type_error) return -1;
    return 0;
}

int cndi_recv_capture_full(void *recv, CNDIVideoFrameInfo *videoOut, CNDIAudioFrameInfo *audioOut, int timeout_ms) {
    if (!recv) return -1;
    NDIlib_video_frame_v2_t video;
    NDIlib_audio_frame_v2_t audio;
    NDIlib_metadata_frame_t metadata;
    memset(&video, 0, sizeof(video));
    memset(&audio, 0, sizeof(audio));
    memset(&metadata, 0, sizeof(metadata));
    NDIlib_frame_type_e type = NDIlib_recv_capture_v2((NDIlib_recv_instance_t)recv, &video, &audio, &metadata,
                                                       (uint32_t)timeout_ms);
    if (type == NDIlib_frame_type_video) {
        if (videoOut) {
            videoOut->data = video.p_data;
            videoOut->xres = video.xres;
            videoOut->yres = video.yres;
            videoOut->line_stride_in_bytes = video.line_stride_in_bytes;
            videoOut->fourCC = (int)video.FourCC;
            videoOut->frame_rate_n = video.frame_rate_N;
            videoOut->frame_rate_d = video.frame_rate_D;
            videoOut->aspect_ratio = video.picture_aspect_ratio;
            videoOut->timestamp = video.timestamp;
        }
        return (video.frame_format_type & NDIlib_frame_format_type_interleaved) ? 2 : 1;
    }
    if (type == NDIlib_frame_type_audio) {
        if (audioOut) {
            audioOut->data = audio.p_data;
            audioOut->channel_stride_in_bytes = audio.channel_stride_in_bytes;
            audioOut->sample_rate = audio.sample_rate;
            audioOut->channels = audio.no_channels;
            audioOut->samples = audio.no_samples;
            audioOut->timestamp = audio.timestamp;
            return 3;
        }
        NDIlib_recv_free_audio_v2((NDIlib_recv_instance_t)recv, &audio);
        return 0;
    }
    if (type == NDIlib_frame_type_metadata) {
        NDIlib_recv_free_metadata((NDIlib_recv_instance_t)recv, &metadata);
        return 0;
    }
    if (type == NDIlib_frame_type_error) return -1;
    return 0;
}

void cndi_recv_free_audio(void *recv, const float *data) {
    if (!recv || !data) return;
    NDIlib_audio_frame_v2_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.p_data = (float *)data;
    NDIlib_recv_free_audio_v2((NDIlib_recv_instance_t)recv, &frame);
}

void cndi_recv_free_video(void *recv, const uint8_t *data) {
    if (!recv || !data) return;
    NDIlib_video_frame_v2_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.p_data = (uint8_t *)data;
    NDIlib_recv_free_video_v2((NDIlib_recv_instance_t)recv, &frame);
}

void cndi_recv_close(void *recv) {
    if (recv) NDIlib_recv_destroy((NDIlib_recv_instance_t)recv);
}
