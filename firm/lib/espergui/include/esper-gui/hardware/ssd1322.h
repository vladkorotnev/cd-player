#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <esper-gui/display.h>
#include <initializer_list>

namespace Graphics::Hardware {

/// Driver for a 3.12-inch 256x64 SSD1322 module commonly found on Aliexpress and such, configured for 4-wire SPI.
/// Does not use the grayscale capability of the display, it's either 0000 or 1111 in each pixel.
/// @note This was only briefly tested for prototyping (a.k.a. vibecoded with minimal guidance) and some features might be broken.
///       However currently it's the strongest candidate for the ESPer-NEO reference build.

class SSD1322Driver: public DisplayDriver {
public:
    SSD1322Driver(
        spi_host_device_t spi_host,
        gpio_num_t sck_pin,
        gpio_num_t mosi_pin,
        gpio_num_t cs_pin,
        gpio_num_t dc_pin,
        int frequency_hz = DEFAULT_SPI_FREQUENCY_HZ,
        EGSize size = {256, 64}
    );
    SSD1322Driver(
        spi_host_device_t spi_host,
        gpio_num_t sck_pin,
        gpio_num_t mosi_pin,
        gpio_num_t cs_pin,
        gpio_num_t dc_pin,
        EGSize size
    ): SSD1322Driver(spi_host, sck_pin, mosi_pin, cs_pin, dc_pin, DEFAULT_SPI_FREQUENCY_HZ, size) {}
    ~SSD1322Driver() override;

    SSD1322Driver(const SSD1322Driver&) = delete;
    SSD1322Driver& operator=(const SSD1322Driver&) = delete;

    void initialize() override;
    void set_option(DriverOption opt, bool on) override;
    void set_brightness(Brightness brightness) override;
    Brightness get_brightness() override;
    void transfer(const std::vector<EGRect> changes, const BackingBuffer * buffer) override;
    const EGSize& get_size() override { return size; }

private:
    static constexpr int PANEL_WIDTH = 256;
    static constexpr int PANEL_HEIGHT = 64;
    static constexpr int RAM_ROWS = 128;
    static constexpr int FIRST_PANEL_COLUMN = 0x1C;
    static constexpr int PIXELS_PER_COLUMN = 4;
    static constexpr int DEFAULT_SPI_FREQUENCY_HZ = 8000000;
    static constexpr int MAX_SPI_FREQUENCY_HZ = 10000000; // SSD1322 4-wire SPI: 100 ns minimum SCK period.
    static constexpr size_t TRANSFER_BUFFER_BYTES = 512;

    void write_bytes(bool data, const uint8_t * bytes, size_t count);
    void write_command(uint8_t command, std::initializer_list<uint8_t> parameters = {});
    void begin_ram_write(int first_column, int last_column, int first_row, int last_row);
    void write_region(const BackingBuffer& buffer, int x0, int y0, int x1, int y1, int row_offset);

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
    int visible_row_offset = 0;
};

}
