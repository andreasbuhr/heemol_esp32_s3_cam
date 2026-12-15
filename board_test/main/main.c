// Board self-test. Run it with run.py, which prints the results and saves the pictures.
// Results are printed as "RESULT <PASS|FAIL|INFO> <name>: <details>".

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "driver/temperature_sensor.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_camera.h"
#include "esp_event.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "mbedtls/base64.h"
#include "nvs_flash.h"

#define PIN_STATUS_LED 2
#define PIN_RGB_LED 48
#define PIN_SD_CLK 39
#define PIN_SD_CMD 38
#define PIN_SD_D0 40

#define SOAK_SECONDS 60
#define LED_ROUNDS 12
#define LED_FRAMES 4

#define RESULT(ok, name, fmt, ...) \
    printf("RESULT %s %s: " fmt "\n", (ok) ? "PASS" : "FAIL", name, ##__VA_ARGS__)
#define INFO(name, fmt, ...) printf("RESULT INFO %s: " fmt "\n", name, ##__VA_ARGS__)

static temperature_sensor_handle_t s_temp;

static float chip_temperature(void)
{
    float celsius = NAN;
    temperature_sensor_get_celsius(s_temp, &celsius);
    return celsius;
}

// ---------------------------------------------------------------- memory

static void test_psram(void)
{
    size_t size = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    uint32_t *mem = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!mem) {
        RESULT(false, "PSRAM", "allocation of %u bytes failed", (unsigned)size);
        return;
    }
    size_t words = size / sizeof(uint32_t);
    size_t errors = 0;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t invert = pass ? 0xFFFFFFFF : 0;
        for (size_t i = 0; i < words; i++) {
            mem[i] = ((uint32_t)i * 2654435761u) ^ invert;
        }
        for (size_t i = 0; i < words; i++) {
            errors += mem[i] != (((uint32_t)i * 2654435761u) ^ invert);
        }
        vTaskDelay(1);
    }
    free(mem);
    RESULT(errors == 0, "PSRAM", "%u KB written and read twice, %u errors",
           (unsigned)(size / 1024), (unsigned)errors);
}

static void test_flash(void)
{
    // Unused areas: the middle and the very end of the 16 MB chip.
    static const uint32_t offsets[] = {0x800000, 0xFF0000};
    const size_t size = 0x10000;
    uint8_t *out = heap_caps_malloc(size, MALLOC_CAP_INTERNAL);
    uint8_t *in = heap_caps_malloc(size, MALLOC_CAP_INTERNAL);
    bool ok = out && in;
    for (int i = 0; ok && i < 2; i++) {
        for (size_t b = 0; b < size; b++) {
            out[b] = (uint8_t)(b * 31 + (b >> 8) + i * 77);
        }
        ok = esp_flash_erase_region(NULL, offsets[i], size) == ESP_OK &&
             esp_flash_write(NULL, out, offsets[i], size) == ESP_OK;
    }
    // Read back after both writes, so that a smaller chip that wraps around is noticed.
    for (int i = 0; ok && i < 2; i++) {
        for (size_t b = 0; b < size; b++) {
            out[b] = (uint8_t)(b * 31 + (b >> 8) + i * 77);
        }
        ok = esp_flash_read(NULL, in, offsets[i], size) == ESP_OK && memcmp(in, out, size) == 0;
    }
    free(out);
    free(in);
    RESULT(ok, "Flash", "64 KB written and read at 8 MB and at the end of 16 MB");
}

// ---------------------------------------------------------------- SD slot

static int high_percent(int pin, gpio_pull_mode_t pull)
{
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_set_pull_mode(pin, pull);
    vTaskDelay(pdMS_TO_TICKS(10));
    int high = 0;
    for (int i = 0; i < 100; i++) {
        high += gpio_get_level(pin);
        esp_rom_delay_us(20);
    }
    return high;
}

static void test_sd(void)
{
    // An SD slot has pull-up resistors, which win against the weak internal pull-down.
    static const struct { const char *name; int pin; } pins[] = {
        {"SD CMD", PIN_SD_CMD}, {"SD D0", PIN_SD_D0}, {"SD CLK", PIN_SD_CLK},
        {"unused pin 21", 21}, {"unused pin 47", 47},
    };
    for (int i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        int down = high_percent(pins[i].pin, GPIO_PULLDOWN_ONLY);
        int up = high_percent(pins[i].pin, GPIO_PULLUP_ONLY);
        INFO("SD wiring", "%s (GPIO %d): high %d%% with pull-down, %d%% with pull-up",
             pins[i].name, pins[i].pin, down, up);
        gpio_reset_pin(pins[i].pin);
    }

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = PIN_SD_CLK;
    slot.cmd = PIN_SD_CMD;
    slot.d0 = PIN_SD_D0;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_vfs_fat_sdmmc_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 2};
    sdmmc_card_t *card = NULL;
    esp_err_t err = esp_vfs_fat_sdmmc_mount("/sd", &host, &slot, &mount, &card);
    if (err == ESP_OK) {
        RESULT(true, "SD card", "mounted, %llu MB",
               (uint64_t)card->csd.capacity * card->csd.sector_size / (1024 * 1024));
        esp_vfs_fat_sdcard_unmount("/sd", card);
    } else {
        INFO("SD card", "no card mounted (%s)", esp_err_to_name(err));
    }
}

// ---------------------------------------------------------------- Wi-Fi

static volatile bool s_scan_run;
static volatile int s_scans, s_scan_errors;

// Prints counts and signal strength only, no network names.
static bool wifi_scan(int *count, int8_t *best)
{
    if (esp_wifi_scan_start(NULL, true) != ESP_OK) {
        return false;
    }
    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    *count = n;
    *best = -127;
    wifi_ap_record_t *aps = calloc(n ? n : 1, sizeof(*aps));
    if (!aps) {
        esp_wifi_clear_ap_list();
        return false;
    }
    esp_wifi_scan_get_ap_records(&n, aps);
    for (int i = 0; i < n; i++) {
        if (aps[i].rssi > *best) {
            *best = aps[i].rssi;
        }
    }
    free(aps);
    return true;
}

static void scan_task(void *arg)
{
    while (s_scan_run) {
        int count;
        int8_t best;
        if (wifi_scan(&count, &best)) {
            s_scans++;
        } else {
            s_scan_errors++;
        }
    }
    xTaskNotifyGive((TaskHandle_t)arg);
    vTaskDelete(NULL);
}

static void test_wifi(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    for (int i = 0; i < 3; i++) {
        int count = 0;
        int8_t best = -127;
        bool ok = wifi_scan(&count, &best);
        RESULT(ok && count > 0, "Wi-Fi scan", "%d networks, strongest %d dBm", count, best);
    }
}

// ---------------------------------------------------------------- camera

static camera_config_t s_camera = {
    .pin_pwdn = -1, .pin_reset = -1, .pin_xclk = 15, .pin_sccb_sda = 4, .pin_sccb_scl = 5,
    .pin_d7 = 16, .pin_d6 = 17, .pin_d5 = 18, .pin_d4 = 12,
    .pin_d3 = 10, .pin_d2 = 8, .pin_d1 = 9, .pin_d0 = 11,
    .pin_vsync = 6, .pin_href = 7, .pin_pclk = 13,
    .xclk_freq_hz = 20000000,
    .ledc_timer = LEDC_TIMER_0, .ledc_channel = LEDC_CHANNEL_0,
    .jpeg_quality = 10, .fb_count = 2,
    .fb_location = CAMERA_FB_IN_PSRAM,
};

static bool start_camera(pixformat_t format, framesize_t size, camera_grab_mode_t grab)
{
    s_camera.pixel_format = format;
    s_camera.frame_size = size;
    s_camera.grab_mode = grab;
    esp_err_t err = esp_camera_init(&s_camera);
    if (err != ESP_OK) {
        RESULT(false, "Camera init", "%s", esp_err_to_name(err));
    }
    return err == ESP_OK;
}

static void skip_frames(int count)
{
    while (count-- > 0) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (fb) {
            esp_camera_fb_return(fb);
        }
    }
}

static bool jpeg_complete(const camera_fb_t *fb)
{
    if (fb->len < 100 || fb->buf[0] != 0xFF || fb->buf[1] != 0xD8) {
        return false;
    }
    // The driver may leave a few padding bytes after the end marker.
    for (size_t i = fb->len - 2; i > fb->len - 64; i--) {
        if (fb->buf[i] == 0xFF && fb->buf[i + 1] == 0xD9) {
            return true;
        }
    }
    return false;
}

static void send_picture(const char *name)
{
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        RESULT(false, "Picture", "%s: capture failed", name);
        return;
    }
    printf("<<<JPEG %s %u %u %u %08" PRIx32 "\n", name, (unsigned)fb->len, (unsigned)fb->width,
           (unsigned)fb->height, esp_rom_crc32_le(0, fb->buf, fb->len));
    for (size_t pos = 0; pos < fb->len; pos += 57) {
        unsigned char line[80];
        size_t written = 0;
        size_t chunk = fb->len - pos < 57 ? fb->len - pos : 57;
        mbedtls_base64_encode(line, sizeof(line), &written, fb->buf + pos, chunk);
        printf("%.*s\n", (int)written, line);
    }
    printf(">>>END\n");
    esp_camera_fb_return(fb);
}

static void test_resolutions(void)
{
    static const struct { const char *name; framesize_t size; } sizes[] = {
        {"640x480", FRAMESIZE_VGA}, {"1280x720", FRAMESIZE_HD},
        {"1600x1200", FRAMESIZE_UXGA}, {"2048x1536", FRAMESIZE_QXGA},
    };
    sensor_t *sensor = esp_camera_sensor_get();
    for (int i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        sensor->set_framesize(sensor, sizes[i].size);
        skip_frames(5);
        int good = 0;
        const int total = 20;
        int64_t start = esp_timer_get_time();
        for (int f = 0; f < total; f++) {
            camera_fb_t *fb = esp_camera_fb_get();
            if (fb) {
                good += jpeg_complete(fb);
                esp_camera_fb_return(fb);
            }
        }
        double fps = total / ((esp_timer_get_time() - start) / 1e6);
        RESULT(good == total, "Camera", "%s: %d of %d pictures complete, %.1f per second",
               sizes[i].name, good, total, fps);
    }
}

static void test_soak(void)
{
    sensor_t *sensor = esp_camera_sensor_get();
    sensor->set_framesize(sensor, FRAMESIZE_UXGA);
    skip_frames(5);
    float before = chip_temperature();
    s_scan_run = true;
    xTaskCreate(scan_task, "scan", 4096, xTaskGetCurrentTaskHandle(), 5, NULL);

    int total = 0, bad = 0;
    int64_t end = esp_timer_get_time() + SOAK_SECONDS * 1000000LL;
    while (esp_timer_get_time() < end) {
        camera_fb_t *fb = esp_camera_fb_get();
        total++;
        bad += !fb || !jpeg_complete(fb);
        if (fb) {
            esp_camera_fb_return(fb);
        }
    }
    s_scan_run = false;
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    RESULT(bad == 0 && s_scan_errors == 0, "Camera with Wi-Fi",
           "%d s, %d pictures, %d incomplete, %d scans, %d scan errors, chip %.0f -> %.0f C",
           SOAK_SECONDS, total, bad, s_scans, s_scan_errors, before, chip_temperature());
}

// ---------------------------------------------------------------- LEDs, seen by the camera

static bool mean_rgb(double out[3])
{
    double sum[3] = {0};
    for (int f = 0; f < LED_FRAMES; f++) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            return false;
        }
        uint32_t r = 0, g = 0, b = 0;
        size_t pixels = fb->len / 2;
        for (size_t i = 0; i < pixels; i++) {
            uint16_t p = (fb->buf[2 * i] << 8) | fb->buf[2 * i + 1];
            r += (p >> 11) << 3;
            g += ((p >> 5) & 0x3F) << 2;
            b += (p & 0x1F) << 3;
        }
        esp_camera_fb_return(fb);
        sum[0] += (double)r / pixels;
        sum[1] += (double)g / pixels;
        sum[2] += (double)b / pixels;
    }
    for (int c = 0; c < 3; c++) {
        out[c] = sum[c] / LED_FRAMES;
    }
    return true;
}

static led_strip_handle_t s_rgb;

static void set_led(int which, bool on)
{
    if (which == 3) {
        gpio_set_level(PIN_STATUS_LED, on);
    } else {
        led_strip_set_pixel(s_rgb, 0, on && which == 0 ? 255 : 0, on && which == 1 ? 255 : 0,
                            on && which == 2 ? 255 : 0);
        led_strip_refresh(s_rgb);
    }
}

static void test_leds(void)
{
    static const char *names[] = {"RGB LED red", "RGB LED green", "RGB LED blue", "Status LED"};
    sensor_t *sensor = esp_camera_sensor_get();
    skip_frames(20);
    sensor->set_exposure_ctrl(sensor, 0);
    sensor->set_gain_ctrl(sensor, 0);
    sensor->set_whitebal(sensor, 0);
    skip_frames(5);

    for (int led = 0; led < 4; led++) {
        double sum[3] = {0}, squares[3] = {0};
        bool ok = true;
        for (int round = 0; ok && round < LED_ROUNDS; round++) {
            double off[3], on[3];
            set_led(led, false);
            skip_frames(3);
            ok = mean_rgb(off);
            set_led(led, true);
            skip_frames(3);
            ok = ok && mean_rgb(on);
            for (int c = 0; ok && c < 3; c++) {
                double d = on[c] - off[c];
                sum[c] += d;
                squares[c] += d * d;
            }
        }
        set_led(led, false);
        if (!ok) {
            RESULT(false, names[led], "capture failed");
            continue;
        }
        double mean[3], error[3];
        for (int c = 0; c < 3; c++) {
            mean[c] = sum[c] / LED_ROUNDS;
            double variance = (squares[c] - LED_ROUNDS * mean[c] * mean[c]) / (LED_ROUNDS - 1);
            error[c] = sqrt(variance > 0 ? variance / LED_ROUNDS : 0);
        }
        INFO(names[led], "brightness change R %+.2f (+-%.2f) G %+.2f (+-%.2f) B %+.2f (+-%.2f)",
             mean[0], error[0], mean[1], error[1], mean[2], error[2]);
    }
}

// ----------------------------------------------------------------

void app_main(void)
{
    usb_serial_jtag_driver_config_t usb = {.tx_buffer_size = 4096, .rx_buffer_size = 256};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();
    vTaskDelay(pdMS_TO_TICKS(2000));

    printf("TESTS START\n");
    INFO("Reset reason", "%d", esp_reset_reason());

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    temperature_sensor_config_t temp = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    ESP_ERROR_CHECK(temperature_sensor_install(&temp, &s_temp));
    ESP_ERROR_CHECK(temperature_sensor_enable(s_temp));
    INFO("Chip temperature", "%.0f C", chip_temperature());

    led_strip_config_t strip = {.strip_gpio_num = PIN_RGB_LED, .max_leds = 1};
    led_strip_rmt_config_t rmt = {.resolution_hz = 10 * 1000 * 1000};
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip, &rmt, &s_rgb));
    led_strip_clear(s_rgb);
    gpio_reset_pin(PIN_STATUS_LED);
    gpio_set_direction(PIN_STATUS_LED, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_STATUS_LED, 0);

    test_psram();
    test_flash();
    test_sd();
    test_wifi();

    if (start_camera(PIXFORMAT_RGB565, FRAMESIZE_QVGA, CAMERA_GRAB_LATEST)) {
        test_leds();
        esp_camera_deinit();
    }
    if (start_camera(PIXFORMAT_JPEG, FRAMESIZE_QXGA, CAMERA_GRAB_WHEN_EMPTY)) {
        test_resolutions();
        test_soak();

        sensor_t *sensor = esp_camera_sensor_get();
        sensor->set_framesize(sensor, FRAMESIZE_QXGA);
        skip_frames(10);
        send_picture("full_resolution");
        sensor->set_framesize(sensor, FRAMESIZE_SVGA);
        sensor->set_colorbar(sensor, 1);
        skip_frames(10);
        send_picture("colorbar");
        sensor->set_colorbar(sensor, 0);
        esp_camera_deinit();
    }
    INFO("Free heap", "minimum %" PRIu32 " bytes", esp_get_minimum_free_heap_size());
    printf("TESTS DONE\n");

    // Keep the LEDs cycling so that they can be checked by eye.
    for (int led = 0;; led = (led + 1) % 4) {
        set_led(led, true);
        vTaskDelay(pdMS_TO_TICKS(700));
        set_led(led, false);
        vTaskDelay(pdMS_TO_TICKS(300));
    }
}
