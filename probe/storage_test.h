#ifndef STORAGE_TEST_H
#define STORAGE_TEST_H

#include <stddef.h>
#include <stdbool.h>

void storage_test_card(char *reply, size_t size);
void storage_test_rom(char *reply, size_t size, bool full_file);

#endif
