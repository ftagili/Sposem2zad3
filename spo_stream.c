#include "spo_stream.h"

#include <stdlib.h>
#include <string.h>

int spo_stream_init(SpoStream *stream, size_t capacity) {
    if (stream == NULL || capacity == 0u) {
        return 0;
    }
    stream->buffer = (unsigned char *)malloc(capacity);
    if (stream->buffer == NULL) {
        return 0;
    }
    stream->capacity = capacity;
    stream->head = 0u;
    stream->length = 0u;
    stream->closed = 0;
    return 1;
}

void spo_stream_free(SpoStream *stream) {
    if (stream == NULL) {
        return;
    }
    free(stream->buffer);
    memset(stream, 0, sizeof(*stream));
}

size_t spo_stream_available(const SpoStream *stream) {
    return stream == NULL ? 0u : stream->length;
}

size_t spo_stream_space(const SpoStream *stream) {
    if (stream == NULL || stream->capacity < stream->length) {
        return 0u;
    }
    return stream->capacity - stream->length;
}

size_t spo_stream_write(SpoStream *stream, const unsigned char *data, size_t size) {
    size_t written = 0u;
    if (stream == NULL || data == NULL || stream->closed) {
        return 0u;
    }
    while (written < size && stream->length < stream->capacity) {
        size_t tail = (stream->head + stream->length) % stream->capacity;
        stream->buffer[tail] = data[written++];
        stream->length++;
    }
    return written;
}

size_t spo_stream_read(SpoStream *stream, unsigned char *data, size_t size) {
    size_t got = 0u;
    if (stream == NULL || data == NULL) {
        return 0u;
    }
    while (got < size && stream->length > 0u) {
        data[got++] = stream->buffer[stream->head];
        stream->head = (stream->head + 1u) % stream->capacity;
        stream->length--;
    }
    return got;
}

void spo_stream_close(SpoStream *stream) {
    if (stream != NULL) {
        stream->closed = 1;
    }
}

int spo_device_open(SpoImageDevice *device, const char *path) {
    if (device == NULL || path == NULL) {
        return 0;
    }
    memset(device, 0, sizeof(*device));
    device->file = fopen(path, "rb");
    return device->file != NULL;
}

void spo_device_close(SpoImageDevice *device) {
    if (device == NULL) {
        return;
    }
    if (device->file != NULL) {
        fclose(device->file);
    }
    memset(device, 0, sizeof(*device));
}

int spo_device_submit_read(SpoImageDevice *device, SpoReadRequest *request,
                           unsigned long long offset, size_t size, SpoStream *out) {
    if (device == NULL || device->file == NULL || request == NULL || out == NULL ||
        device->active != NULL) {
        return 0;
    }
    memset(request, 0, sizeof(*request));
    request->offset = offset;
    request->size = size;
    request->out = out;
    request->ok = 1;
    device->active = request;
    return 1;
}

int spo_device_pump(SpoImageDevice *device) {
    SpoReadRequest *request;
    size_t room;
    size_t want;
    size_t got;
    size_t wrote;

    if (device == NULL || device->file == NULL || device->active == NULL) {
        return 0;
    }
    request = device->active;
    if (request->copied >= request->size) {
        request->done = 1;
        spo_stream_close(request->out);
        device->active = NULL;
        return 1;
    }
    room = spo_stream_space(request->out);
    if (room == 0u) {
        return 1;
    }
    want = request->size - request->copied;
    if (want > sizeof(device->scratch)) {
        want = sizeof(device->scratch);
    }
    if (want > room) {
        want = room;
    }
    if (fseek(device->file, (long)(request->offset + request->copied), SEEK_SET) != 0) {
        request->ok = 0;
        request->done = 1;
        spo_stream_close(request->out);
        device->active = NULL;
        return 1;
    }
    got = fread(device->scratch, 1u, want, device->file);
    if (got == 0u && want > 0u) {
        request->ok = 0;
        request->done = 1;
        spo_stream_close(request->out);
        device->active = NULL;
        return 1;
    }
    wrote = spo_stream_write(request->out, device->scratch, got);
    request->copied += wrote;
    device->pump_count++;
    if (wrote < got || request->copied >= request->size) {
        request->done = request->copied >= request->size;
        if (request->done) {
            spo_stream_close(request->out);
            device->active = NULL;
        }
    }
    return 1;
}

int spo_device_read_exact(SpoImageDevice *device, unsigned long long offset,
                          void *out, size_t size) {
    SpoStream stream;
    SpoReadRequest request;
    unsigned char *cursor = (unsigned char *)out;
    size_t got = 0u;

    if (out == NULL && size > 0u) {
        return 0;
    }
    if (!spo_stream_init(&stream, 8192u)) {
        return 0;
    }
    if (!spo_device_submit_read(device, &request, offset, size, &stream)) {
        spo_stream_free(&stream);
        return 0;
    }
    while (got < size) {
        size_t part;
        if (!spo_device_pump(device)) {
            break;
        }
        part = spo_stream_read(&stream, cursor + got, size - got);
        got += part;
        if (part == 0u && stream.closed && device->active == NULL) {
            break;
        }
    }
    spo_stream_free(&stream);
    return got == size && request.ok;
}
