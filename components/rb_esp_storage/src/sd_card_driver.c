#include "sd_card_driver.h"

#include <stdlib.h>

#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

struct rb_sd_card {
    sdmmc_card_t* card;
    bool spi;
    int spi_host;
};

/* One card at most: storage for the handle, no allocation. */
static struct rb_sd_card s_card;

static esp_vfs_fat_mount_config_t mount_config(int max_files)
{
    esp_vfs_fat_mount_config_t config = VFS_FAT_MOUNT_DEFAULT_CONFIG();
    config.format_if_mount_failed = false; /* never format a user's card */
    config.max_files = max_files;
    return config;
}

esp_err_t rb_sd_mount_spi(const char* base_path, rb_sd_spi_host_t spi_host, int sck, int mosi, int miso, int cs,
                          int card_detect, int max_files, rb_sd_card_t** out_card)
{
    spi_host_device_t host_id;
    switch (spi_host) {
    case RB_SD_SPI2:
        host_id = SPI2_HOST;
        break;
    case RB_SD_SPI3:
        host_id = SPI3_HOST;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    /* The same host_id is used for the SDSPI host, the bus and the device. */
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = host_id;
    spi_bus_config_t bus = {
        .mosi_io_num = mosi,
        .miso_io_num = miso,
        .sclk_io_num = sck,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4000,
    };
    esp_err_t err = spi_bus_initialize(host_id, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        return err;
    }

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = host_id;
    slot.gpio_cs = (gpio_num_t)cs;
    slot.gpio_cd = card_detect < 0 ? SDSPI_SLOT_NO_CD : (gpio_num_t)card_detect;

    const esp_vfs_fat_mount_config_t config = mount_config(max_files);
    sdmmc_card_t* card = NULL;
    err = esp_vfs_fat_sdspi_mount(base_path, &host, &slot, &config, &card);
    if (err != ESP_OK) {
        spi_bus_free(host_id);
        return err;
    }
    s_card.card = card;
    s_card.spi = true;
    s_card.spi_host = (int)host_id;
    *out_card = &s_card;
    return ESP_OK;
}

esp_err_t rb_sd_mount_sdmmc(const char* base_path, int width, int max_files, rb_sd_card_t** out_card)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = (uint8_t)width;

    const esp_vfs_fat_mount_config_t config = mount_config(max_files);
    sdmmc_card_t* card = NULL;
    const esp_err_t err = esp_vfs_fat_sdmmc_mount(base_path, &host, &slot, &config, &card);
    if (err != ESP_OK) {
        return err;
    }
    s_card.card = card;
    s_card.spi = false;
    s_card.spi_host = -1;
    *out_card = &s_card;
    return ESP_OK;
}

uint32_t rb_sd_capacity_mb(const rb_sd_card_t* card)
{
    if (card == NULL || card->card == NULL) {
        return 0;
    }
    const uint64_t bytes = (uint64_t)card->card->csd.capacity * (uint64_t)card->card->csd.sector_size;
    return (uint32_t)(bytes / (1024u * 1024u));
}

esp_err_t rb_sd_unmount(const char* base_path, rb_sd_card_t* card)
{
    const esp_err_t err = esp_vfs_fat_sdcard_unmount(base_path, card->card);
    if (card->spi) {
        spi_bus_free((spi_host_device_t)card->spi_host);
    }
    card->card = NULL;
    return err;
}
