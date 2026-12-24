#ifndef MODEL_S_STATE_STREAM_H
#define MODEL_S_STATE_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#define MODEL_S_STATE_STREAM "model-s-state"

void state_stream_begin(void *data, size_t size, bool writing);
size_t state_stream_end(void);

FILE *state_fopen(const char *path, const char *mode);
size_t state_fread(void *data, size_t size, size_t count, FILE *file);
size_t state_fwrite(const void *data, size_t size, size_t count, FILE *file);
long state_ftell(FILE *file);
int state_fseek(FILE *file, long offset, int origin);
int state_fclose(FILE *file);

#ifdef REDIRECT_STATE_STREAM
#define fopen state_fopen
#define fread state_fread
#define fwrite state_fwrite
#define ftell state_ftell
#define fseek state_fseek
#define fclose state_fclose
#endif

#endif
