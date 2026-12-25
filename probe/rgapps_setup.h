#ifndef RGAPPS_SETUP_H
#define RGAPPS_SETUP_H

#include <stdbool.h>
#include <stddef.h>

bool rgapps_setup_available(void);
bool rgapps_setup_run(char *error_msg, size_t error_size);

#endif
