#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <esper-gui/display.h>

namespace Graphics::Hardware {

/// Driver for 1.71inch 128x32 module commonly found on Aliexpress and such.
/// @note This was only briefly tested for prototyping (a.k.a. vibecoded with minimal guidance) and some features might be broken.
class SSD1312Driver: public DisplayDriver {
public:
    SSD1312Driver(
        spi_host_device_t spi_host,
        gpio_num_t sck_pin,
        gpio_num_t mosi_pin,
        gpio_num_t cs_pin,
        gpio_num_t dc_pin,
        int frequency_hz = DEFAULT_SPI_FREQUENCY_HZ,
        EGSize size = {128, 32}
    );
    SSD1312Driver(
        spi_host_device_t spi_host,
        gpio_num_t sck_pin,
        gpio_num_t mosi_pin,
        gpio_num_t cs_pin,
        gpio_num_t dc_pin,
        EGSize size
    ): SSD1312Driver(spi_host, sck_pin, mosi_pin, cs_pin, dc_pin, DEFAULT_SPI_FREQUENCY_HZ, size) {}
    ~SSD1312Driver() override;

    SSD1312Driver(const SSD1312Driver&) = delete;
    SSD1312Driver& operator=(const SSD1312Driver&) = delete;

    void initialize() override;
    void set_option(DriverOption opt, bool on) override;
    void set_brightness(Brightness brightness) override;
    Brightness get_brightness() override;
    void transfer(const std::vector<EGRect> changes, const BackingBuffer * buffer) override;
    const EGSize& get_size() override { return size; }

private:
    static constexpr int CONTROLLER_WIDTH = 128;
    static constexpr int CONTROLLER_HEIGHT = 64;
    static constexpr int PAGE_HEIGHT = 8;
    static constexpr int DEFAULT_SPI_FREQUENCY_HZ = 8000000;
    static constexpr int MAX_SPI_FREQUENCY_HZ = 20000000; // 50 ns minimum SCK period.

    static uint8_t reverse_bits(uint8_t value);
    void write_bytes(bool data, const uint8_t * bytes, size_t count);
    void write_page(int page, int column, const uint8_t * pixels, size_t count);
    void transfer_span(const BackingBuffer& buffer, int page, int page_offset, int first, int end);
    void transfer_hidden_frame(const BackingBuffer& buffer);
    void set_power(bool on);

    const EGSize size;
    const spi_host_device_t spi_host;
    const gpio_num_t sck_pin;
    const gpio_num_t mosi_pin;
    const gpio_num_t cs_pin;
    const gpio_num_t dc_pin;
    const int frequency_hz;
    SemaphoreHandle_t mutex;
    spi_device_handle_t spi_device = nullptr;
    size_t max_transfer_bytes = 0;
    bool owns_spi_bus = false;
    bool double_buffering = false;
    int visible_page_offset = 0;
};

}
