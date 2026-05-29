#ifndef SPO_STREAM_H
#define SPO_STREAM_H

#include <stddef.h>
#include <stdio.h>

typedef struct SpoStream {
    unsigned char *buffer;
    size_t capacity;
    size_t head;
    size_t length;
    int closed;
} SpoStream;

typedef struct SpoReadRequest {
    unsigned long long offset;
    size_t size;
    size_t copied;
    int done;
    int ok;
    SpoStream *out;
} SpoReadRequest;

typedef struct SpoImageDevice {
    FILE *file;
    SpoReadRequest *active;
    unsigned char scratch[4096];
    size_t pump_count;
} SpoImageDevice;

int spo_stream_init(SpoStream *stream, size_t capacity);
void spo_stream_free(SpoStream *stream);
size_t spo_stream_available(const SpoStream *stream);
size_t spo_stream_space(const SpoStream *stream);
size_t spo_stream_write(SpoStream *stream, const unsigned char *data, size_t size);
size_t spo_stream_read(SpoStream *stream, unsigned char *data, size_t size);
void spo_stream_close(SpoStream *stream);

int spo_device_open(SpoImageDevice *device, const char *path);
void spo_device_close(SpoImageDevice *device);
int spo_device_submit_read(SpoImageDevice *device, SpoReadRequest *request,
                           unsigned long long offset, size_t size, SpoStream *out);
int spo_device_pump(SpoImageDevice *device);
int spo_device_read_exact(SpoImageDevice *device, unsigned long long offset,
                          void *out, size_t size);

#endif
