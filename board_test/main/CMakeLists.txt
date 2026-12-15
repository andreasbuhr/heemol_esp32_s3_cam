idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_driver_gpio esp_driver_tsens esp_driver_usb_serial_jtag
                                     esp_driver_sdmmc esp_event esp_netif esp_psram esp_rom
                                     esp_timer esp_wifi fatfs mbedtls nvs_flash spi_flash)
