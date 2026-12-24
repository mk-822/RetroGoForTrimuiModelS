#include "state_stream.h"

#include <stdint.h>
#include <string.h>

static struct {
    unsigned char *data;
    size_t limit, length, offset;
    bool writing, failed;
} stream;

static FILE placeholder;

void state_stream_begin(void *data, size_t size, bool writing)
{
    stream.data = data;
    stream.limit = size;
    stream.length = writing ? 0 : size;
    stream.offset = 0;
    stream.writing = writing;
    stream.failed = false;
}

size_t state_stream_end(void)
{
    stream.data = NULL;
    return stream.failed ? 0 : stream.length;
}

FILE *state_fopen(const char *path, const char *mode)
{
    if (strcmp(path, MODEL_S_STATE_STREAM) != 0) {
        return fopen(path, mode);
    }
    return stream.data && mode[0] == (stream.writing ? 'w' : 'r') ? &placeholder : NULL;
}

size_t state_fread(void *data, size_t size, size_t count, FILE *file)
{
    if (file != &placeholder) {
        return fread(data, size, count, file);
    }
    if (!size || stream.writing || !stream.data) {
        return 0;
    }
    size_t available = (stream.length - stream.offset) / size;
    count = count < available ? count : available;
    memcpy(data, stream.data + stream.offset, count * size);
    stream.offset += count * size;
    return count;
}

size_t state_fwrite(const void *data, size_t size, size_t count, FILE *file)
{
    if (file != &placeholder) {
        return fwrite(data, size, count, file);
    }
    if (!size || !stream.writing || !stream.data || count > (stream.limit - stream.offset) / size) {
        stream.failed = true;
        return 0;
    }
    memcpy(stream.data + stream.offset, data, count * size);
    stream.offset += count * size;
    if (stream.offset > stream.length) {
        stream.length = stream.offset;
    }
    return count;
}

long state_ftell(FILE *file)
{
    return file == &placeholder ? (long)stream.offset : ftell(file);
}

int state_fseek(FILE *file, long offset, int origin)
{
    if (file != &placeholder) {
        return fseek(file, offset, origin);
    }
    size_t base;
    switch (origin) {
        case SEEK_SET: base = 0; break;
        case SEEK_CUR: base = stream.offset; break;
        case SEEK_END: base = stream.length; break;
        default: return -1;
    }
    int64_t target = (int64_t)base + offset;
    if (target < 0 || (uint64_t)target > stream.length) {
        stream.failed = true;
        return -1;
    }
    stream.offset = (size_t)target;
    return 0;
}

int state_fclose(FILE *file)
{
    return file == &placeholder ? 0 : fclose(file);
}
