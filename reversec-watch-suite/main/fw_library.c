#include "fw_library.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_spiffs.h"
#include "esp_log.h"

static const char *TAG = "fwlib";

esp_err_t fw_library_mount(void) {
    esp_vfs_spiffs_conf_t conf = {
        .base_path = FW_LIB_MOUNT_PATH,
        .partition_label = "fwlib",
        .max_files = 6,
        .format_if_mount_failed = true,
    };
    esp_err_t err = esp_vfs_spiffs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(err));
    }
    return err;
}

static size_t file_size_of(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > 0) {
        return (size_t)st.st_size;
    }
    return 0;
}

esp_err_t fw_library_scan(fw_library_t *lib) {
    memset(lib, 0, sizeof(*lib));
    esp_spiffs_info("fwlib", &lib->total_bytes, &lib->used_bytes);

    FILE *f = fopen(FW_LIB_MOUNT_PATH "/manifest.txt", "r");
    if (!f) {
        ESP_LOGW(TAG, "No manifest.txt in %s (library empty)", FW_LIB_MOUNT_PATH);
        return ESP_OK;
    }

    char line[160];
    while (fgets(line, sizeof(line), f) && lib->count < FW_LIB_MAX_ITEMS) {
        /* Strip trailing CR/LF */
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0 || line[0] == '#') continue;

        /* Format: display_name|dat_filename|bin_filename */
        char *p1 = strchr(line, '|');
        if (!p1) continue;
        *p1++ = '\0';
        char *p2 = strchr(p1, '|');
        if (!p2) continue;
        *p2++ = '\0';

        fw_pkg_t *pkg = &lib->items[lib->count];
        snprintf(pkg->name, sizeof(pkg->name), "%.23s", line);
        snprintf(pkg->dat_path, sizeof(pkg->dat_path), "%s/%.48s", FW_LIB_MOUNT_PATH, p1);
        snprintf(pkg->bin_path, sizeof(pkg->bin_path), "%s/%.48s", FW_LIB_MOUNT_PATH, p2);
        pkg->dat_size = file_size_of(pkg->dat_path);
        pkg->bin_size = file_size_of(pkg->bin_path);

        if (pkg->dat_size > 0 && pkg->bin_size > 0) {
            lib->count++;
        } else {
            ESP_LOGW(TAG, "Skipping incomplete package %s", pkg->name);
        }
    }

    fclose(f);
    ESP_LOGI(TAG, "Loaded %d firmware package(s)", lib->count);
    return ESP_OK;
}
