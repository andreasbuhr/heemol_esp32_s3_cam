// Takes a picture every few seconds and prints it as base64 over USB.
// Use capture.py on the computer to save the picture as a JPEG file.

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_camera.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

static const char *TAG = "camera_test";

#define WARMUP_FRAMES 10
#define BYTES_PER_LINE 57 // 76 base64 characters

static camera_config_t camera_config = {
    .pin_pwdn = -1,
    .pin_reset = -1,
    .pin_xclk = 15,
    .pin_sccb_sda = 4,
    .pin_sccb_scl = 5,
    .pin_d7 = 16,
    .pin_d6 = 17,
    .pin_d5 = 18,
    .pin_d4 = 12,
    .pin_d3 = 10,
    .pin_d2 = 8,
    .pin_d1 = 9,
    .pin_d0 = 11,
    .pin_vsync = 6,
    .pin_href = 7,
    .pin_pclk = 13,

    .xclk_freq_hz = 20000000,
    .ledc_timer = LEDC_TIMER_0,
    .ledc_channel = LEDC_CHANNEL_0,

    .pixel_format = PIXFORMAT_JPEG,
    .frame_size = FRAMESIZE_UXGA,
    .jpeg_quality = 10,
    .fb_count = 2,
    .fb_location = CAMERA_FB_IN_PSRAM,
    .grab_mode = CAMERA_GRAB_LATEST,
};

static esp_err_t init_camera(void)
{
    esp_err_t err = esp_camera_init(&camera_config);
    if (err == ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Sensor has no JPEG encoder, using RGB565 at VGA");
        camera_config.pixel_format = PIXFORMAT_RGB565;
        camera_config.frame_size = FRAMESIZE_VGA;
        err = esp_camera_init(&camera_config);
    }
    return err;
}

static void send_jpeg(const uint8_t *data, size_t len, size_t width, size_t height)
{
    printf("\n<<<JPEG %u %u %u %08" PRIx32 "\n", (unsigned)len, (unsigned)width,
           (unsigned)height, esp_rom_crc32_le(0, data, len));
    for (size_t pos = 0; pos < len; pos += BYTES_PER_LINE) {
        size_t chunk = len - pos < BYTES_PER_LINE ? len - pos : BYTES_PER_LINE;
        unsigned char line[80];
        size_t written = 0;
        mbedtls_base64_encode(line, sizeof(line), &written, data + pos, chunk);
        printf("%.*s\n", (int)written, line);
    }
    printf(">>>END\n");
    fflush(stdout);
}

static void take_picture(void)
{
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        ESP_LOGE(TAG, "Capture failed");
        return;
    }
    if (fb->format == PIXFORMAT_JPEG) {
        send_jpeg(fb->buf, fb->len, fb->width, fb->height);
    } else {
        uint8_t *jpeg = NULL;
        size_t len = 0;
        if (frame2jpg(fb, 85, &jpeg, &len)) {
            send_jpeg(jpeg, len, fb->width, fb->height);
            free(jpeg);
        } else {
            ESP_LOGE(TAG, "JPEG conversion failed");
        }
    }
    esp_camera_fb_return(fb);
}

void app_main(void)
{
    // Blocking driver, so that large pictures are not cut off.
    usb_serial_jtag_driver_config_t usb = {.tx_buffer_size = 4096, .rx_buffer_size = 256};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();

    esp_err_t err = init_camera();
    while (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed: %s", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(3000));
        err = init_camera();
    }

    sensor_t *sensor = esp_camera_sensor_get();
    camera_sensor_info_t *info = esp_camera_sensor_get_info(&sensor->id);

    // Let exposure and white balance settle.
    for (int i = 0; i < WARMUP_FRAMES; i++) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (fb) {
            esp_camera_fb_return(fb);
        }
    }

    while (true) {
        ESP_LOGI(TAG, "Sensor: %s (PID 0x%04x)", info ? info->name : "unknown", sensor->id.PID);
        take_picture();
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
