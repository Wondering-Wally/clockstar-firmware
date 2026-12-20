#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define FW_LIB_MOUNT_PATH   "/fwlib"
#define FW_LIB_MAX_ITEMS    16

typedef struct {
    char name[24];
    char dat_path[64];
    char bin_path[64];
    size_t dat_size;
    size_t bin_size;
} fw_pkg_t;

typedef struct {
    fw_pkg_t items[FW_LIB_MAX_ITEMS];
    int count;
    size_t total_bytes;
    size_t used_bytes;
} fw_library_t;

esp_err_t fw_library_mount(void);
esp_err_t fw_library_scan(fw_library_t *lib);
