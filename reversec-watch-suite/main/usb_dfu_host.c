#include "usb_dfu_host.h"
#include "board_clockstar_v2.h"
#include "nrf_sniffer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "esp_log.h"
#include "usb/usb_host.h"
#include "usb/cdc_acm_host.h"

static const char *TAG = "usb_dfu_host";

static bool s_started = false;
static SemaphoreHandle_t s_lock = NULL;
static usb_dev_info_t s_dev = { .kind = USB_DEV_NONE, .vid = 0, .pid = 0 };
static StreamBufferHandle_t s_rx_stream = NULL;
static cdc_acm_dev_hdl_t s_cdc_dev = NULL;
static volatile bool s_dev_disconnected = false;

static void usb_lib_task(void *arg) {
    while (1) {
        uint32_t event_flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

static void new_dev_cb(usb_device_handle_t usb_dev) {
    const usb_device_desc_t *desc = NULL;
    if (usb_host_get_device_descriptor(usb_dev, &desc) != ESP_OK || !desc) {
        return;
    }
    uint16_t vid = desc->idVendor;
    uint16_t pid = desc->idProduct;

    usb_dev_kind_t kind = USB_DEV_OTHER;
    if (vid == USB_VID_NORDIC && (pid == USB_PID_NRF52_DFU || pid == USB_PID_NRF52_DFU2)) {
        kind = USB_DEV_NORDIC_DFU;
    } else if (vid == USB_VID_NORDIC && pid == USB_PID_NRF_SNIFFER) {
        kind = USB_DEV_NRF_SNIFFER;
    } else if (vid == USB_VID_WHAD && pid == USB_PID_BUTTERFLY) {
        kind = USB_DEV_WHAD_BUTTERFLY;
    }

    ESP_LOGI(TAG, "USB device connected: VID=0x%04X PID=0x%04X kind=%d", vid, pid, kind);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_dev.kind = kind;
    s_dev.vid = vid;
    s_dev.pid = pid;
    xSemaphoreGive(s_lock);
}

static bool handle_rx(const uint8_t *data, size_t data_len, void *arg) {
    if (s_rx_stream && data_len > 0) {
        xStreamBufferSend(s_rx_stream, data, data_len, 0);
    }
    return true;
}

static void handle_event(const cdc_acm_host_dev_event_data_t *event, void *user_ctx) {
    (void)user_ctx;
    if (event->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) {
        ESP_LOGI(TAG, "CDC-ACM device disconnected");
        s_dev_disconnected = true;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_dev.kind = USB_DEV_NONE;
        s_dev.vid = 0;
        s_dev.pid = 0;
        xSemaphoreGive(s_lock);
    }
}

esp_err_t usb_dfu_host_start(void) {
    if (s_started) return ESP_OK;

    s_lock = xSemaphoreCreateMutex();
    s_rx_stream = xStreamBufferCreate(1024, 1);
    if (!s_lock || !s_rx_stream) return ESP_ERR_NO_MEM;

    const usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    esp_err_t err = usb_host_install(&host_cfg);
    if (err != ESP_OK) return err;

    xTaskCreate(usb_lib_task, "usb_lib", 4096, NULL, 10, NULL);

    const cdc_acm_host_driver_config_t cdc_cfg = {
        .driver_task_stack_size = 4096,
        .driver_task_priority = 11,
        .xCoreID = 0,
        .new_dev_cb = new_dev_cb,
    };
    err = cdc_acm_host_install(&cdc_cfg);
    if (err != ESP_OK) return err;

    s_started = true;
    return ESP_OK;
}

void usb_dfu_host_get_device(usb_dev_info_t *out) {
    if (!out) return;
    if (!s_lock) {
        out->kind = USB_DEV_NONE;
        out->vid = 0;
        out->pid = 0;
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_started) {
        uint8_t addrs[4];
        int num_devs = 0;
        if (usb_host_device_addr_list_fill(4, addrs, &num_devs) == ESP_OK && num_devs == 0) {
            s_dev.kind = USB_DEV_NONE;
            s_dev.vid = 0;
            s_dev.pid = 0;
        }
    }
    *out = s_dev;
    xSemaphoreGive(s_lock);
}

typedef struct {
    void (*on_progress)(void *ctx, const char *stage, int percent);
    bool (*should_cancel)(void *ctx);
    void *user_ctx;
} dfu_bridge_ctx_t;

static int tp_write(void *ctx, const uint8_t *data, size_t len, uint32_t timeout_ms) {
    (void)ctx;
    if (!s_cdc_dev || s_dev_disconnected) return -1;
    esp_err_t err = cdc_acm_host_data_tx_blocking(s_cdc_dev, data, len, timeout_ms);
    return (err == ESP_OK && !s_dev_disconnected) ? (int)len : -1;
}

static int tp_read(void *ctx, uint8_t *buf, size_t cap, uint32_t timeout_ms) {
    (void)ctx;
    if (!s_rx_stream || s_dev_disconnected) return -1;
    size_t n = xStreamBufferReceive(s_rx_stream, buf, cap, pdMS_TO_TICKS(timeout_ms));
    if (n == 0 && s_dev_disconnected) return -1;
    return (int)n;
}

static void tp_progress(void *ctx, const char *stage, int percent) {
    dfu_bridge_ctx_t *b = (dfu_bridge_ctx_t *)ctx;
    if (b->on_progress) b->on_progress(b->user_ctx, stage, percent);
}

static bool tp_cancel(void *ctx) {
    dfu_bridge_ctx_t *b = (dfu_bridge_ctx_t *)ctx;
    return b->should_cancel ? b->should_cancel(b->user_ctx) : false;
}

static int file_read_at(void *ctx, size_t offset, uint8_t *buf, size_t len) {
    FILE *f = (FILE *)ctx;
    if (fseek(f, (long)offset, SEEK_SET) != 0) return -1;
    size_t r = fread(buf, 1, len, f);
    return (r == len) ? (int)r : -1;
}

dfu_status_t usb_dfu_host_flash_package(
    const char *dat_path,
    const char *bin_path,
    void (*on_progress)(void *ctx, const char *stage, int percent),
    bool (*should_cancel)(void *ctx),
    void *cb_ctx
) {
    /* Load .dat init packet (typically 130-256 bytes) */
    FILE *f_dat = fopen(dat_path, "rb");
    if (!f_dat) return DFU_ERR_READ_FILE;
    fseek(f_dat, 0, SEEK_END);
    long dat_len = ftell(f_dat);
    fseek(f_dat, 0, SEEK_SET);
    if (dat_len <= 0 || dat_len > 4096) {
        fclose(f_dat);
        return DFU_ERR_READ_FILE;
    }
    uint8_t *dat_buf = malloc((size_t)dat_len);
    if (!dat_buf) {
        fclose(f_dat);
        return DFU_ERR_READ_FILE;
    }
    if (fread(dat_buf, 1, (size_t)dat_len, f_dat) != (size_t)dat_len) {
        free(dat_buf);
        fclose(f_dat);
        return DFU_ERR_READ_FILE;
    }
    fclose(f_dat);

    /* Open firmware .bin for streaming */
    FILE *f_bin = fopen(bin_path, "rb");
    if (!f_bin) {
        free(dat_buf);
        return DFU_ERR_READ_FILE;
    }
    fseek(f_bin, 0, SEEK_END);
    long bin_len = ftell(f_bin);
    fseek(f_bin, 0, SEEK_SET);
    if (bin_len <= 0) {
        fclose(f_bin);
        free(dat_buf);
        return DFU_ERR_READ_FILE;
    }

    /* Open Nordic DFU CDC-ACM device */
    s_dev_disconnected = false;
    xStreamBufferReset(s_rx_stream);
    const cdc_acm_host_device_config_t dev_cfg = {
        .connection_timeout_ms = 5000,
        .out_buffer_size = 512,
        .in_buffer_size = 512,
        .event_cb = handle_event,
        .data_cb = handle_rx,
        .user_arg = NULL,
    };

    usb_dev_info_t info;
    usb_dfu_host_get_device(&info);
    uint16_t target_pid = (info.kind == USB_DEV_NORDIC_DFU) ? info.pid : USB_PID_NRF52_DFU;

    esp_err_t err = cdc_acm_host_open(USB_VID_NORDIC, target_pid, 0, &dev_cfg, &s_cdc_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cdc_acm_host_open failed: %s", esp_err_to_name(err));
        fclose(f_bin);
        free(dat_buf);
        return DFU_ERR_IO;
    }

    cdc_acm_line_coding_t coding = {
        .dwDTERate = 115200,
        .bCharFormat = 0,
        .bParityType = 0,
        .bDataBits = 8,
    };
    cdc_acm_host_line_coding_set(s_cdc_dev, &coding);
    cdc_acm_host_set_control_line_state(s_cdc_dev, true, false);
    vTaskDelay(pdMS_TO_TICKS(50));

    dfu_bridge_ctx_t bridge = {
        .on_progress = on_progress,
        .should_cancel = should_cancel,
        .user_ctx = cb_ctx,
    };
    dfu_transport_t tp = {
        .write = tp_write,
        .read = tp_read,
        .on_progress = tp_progress,
        .should_cancel = tp_cancel,
        .ctx = &bridge,
    };
    dfu_stream_t fw_stream = {
        .total_size = (size_t)bin_len,
        .read_at = file_read_at,
        .ctx = f_bin,
    };

    dfu_status_t st = nordic_dfu_flash(&tp, dat_buf, (size_t)dat_len, &fw_stream);

    if (s_cdc_dev) {
        cdc_acm_host_close(s_cdc_dev);
        s_cdc_dev = NULL;
    }
    fclose(f_bin);
    free(dat_buf);
    return st;
}

esp_err_t usb_dfu_host_sniffer_open(void) {
    if (!s_started) return ESP_ERR_INVALID_STATE;
    if (s_cdc_dev) return ESP_OK;

    usb_dev_info_t info;
    usb_dfu_host_get_device(&info);
    if (info.kind == USB_DEV_NONE) return ESP_ERR_NOT_FOUND;

    s_dev_disconnected = false;
    xStreamBufferReset(s_rx_stream);

    const cdc_acm_host_device_config_t dev_cfg = {
        .connection_timeout_ms = 2000,
        .out_buffer_size = 256,
        .in_buffer_size = 1024,
        .event_cb = handle_event,
        .data_cb = handle_rx,
        .user_arg = NULL,
    };

    esp_err_t err = cdc_acm_host_open(info.vid, info.pid, 0, &dev_cfg, &s_cdc_dev);
    if (err != ESP_OK) return err;

    cdc_acm_line_coding_t coding = {
        .dwDTERate = 1000000,
        .bCharFormat = 0,
        .bParityType = 0,
        .bDataBits = 8,
    };
    cdc_acm_host_line_coding_set(s_cdc_dev, &coding);
    cdc_acm_host_set_control_line_state(s_cdc_dev, true, true);
    vTaskDelay(pdMS_TO_TICKS(50));

    uint8_t cmd[16];
    size_t cmd_len = nrf_sniffer_build_scan_cmd(cmd, sizeof(cmd));
    if (cmd_len > 0) {
        cdc_acm_host_data_tx_blocking(s_cdc_dev, cmd, cmd_len, 500);
    }
    ESP_LOGI(TAG, "Opened nRF Sniffer CDC-ACM (VID=0x%04X PID=0x%04X)", info.vid, info.pid);
    return ESP_OK;
}

int usb_dfu_host_sniffer_read(uint8_t *buf, size_t max_len, uint32_t timeout_ms) {
    if (!s_cdc_dev || s_dev_disconnected) return -1;
    size_t n = xStreamBufferReceive(s_rx_stream, buf, max_len, pdMS_TO_TICKS(timeout_ms));
    return (int)n;
}

void usb_dfu_host_sniffer_close(void) {
    if (s_cdc_dev) {
        cdc_acm_host_close(s_cdc_dev);
        s_cdc_dev = NULL;
    }
}
