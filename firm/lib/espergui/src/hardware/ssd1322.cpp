#include <esper-gui/hardware/ssd1322.h>
#include <esper-core/lock.h>

#include <algorithm>
#include <cstring>
#include <esp_err.h>

namespace Graphics::Hardware {

SSD1322Driver::SSD1322Driver(
    spi_host_device_t spi_host,
    gpio_num_t sck_pin,
    gpio_num_t mosi_pin,
    gpio_num_t cs_pin,
    gpio_num_t dc_pin,
    int frequency_hz,
    EGSize size
):
    size(size),
    spi_host(spi_host),
    sck_pin(sck_pin),
    mosi_pin(mosi_pin),
    cs_pin(cs_pin),
    dc_pin(dc_pin),
    frequency_hz(frequency_hz),
    mutex(xSemaphoreCreateMutex()) {
    if (size.width <= 0 || size.width > PANEL_WIDTH ||
        size.height <= 0 || size.height > PANEL_HEIGHT ||
        frequency_hz <= 0 || frequency_hz > MAX_SPI_FREQUENCY_HZ) {
        ESP_ERROR_CHECK(ESP_ERR_INVALID_ARG);
    }
    ESP_ERROR_CHECK(mutex != nullptr ? ESP_OK : ESP_ERR_NO_MEM);
}

SSD1322Driver::~SSD1322Driver() {
    if (spi_device != nullptr) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(spi_bus_remove_device(spi_device));
    }
    if (owns_spi_bus) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(spi_bus_free(spi_host));
    }
    vSemaphoreDelete(mutex);
}

void SSD1322Driver::initialize() {
    Lock lock(mutex);
    if (spi_device != nullptr) return;

    ESP_ERROR_CHECK(gpio_set_direction(dc_pin, GPIO_MODE_OUTPUT));
    ESP_ERROR_CHECK(gpio_set_level(dc_pin, 0));

    const spi_bus_config_t bus_config = {
        .mosi_io_num = mosi_pin,
        .miso_io_num = -1,
        .sclk_io_num = sck_pin,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = TRANSFER_BUFFER_BYTES,
    };
    const esp_err_t result = spi_bus_initialize(spi_host, &bus_config, SPI_DMA_CH_AUTO);
    if (result == ESP_OK) {
        owns_spi_bus = true;
    } else if (result != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(result);
    }

    const spi_device_interface_config_t device_config = {
        .mode = 0,
        .cs_ena_pretrans = 1,
        .cs_ena_posttrans = 1,
        .clock_speed_hz = frequency_hz,
        .spics_io_num = cs_pin,
        .flags = SPI_DEVICE_HALFDUPLEX,
        .queue_size = 1,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(spi_host, &device_config, &spi_device));
    ESP_ERROR_CHECK(spi_bus_get_max_transaction_len(spi_host, &max_transfer_bytes));

    // Panel settings from Newhaven's NHD-3.12-25664UC serial example.
    // https://support.newhavendisplay.com/hc/en-us/articles/4413877836311
    write_command(0xFD, {0x12}); // Unlock commands.
    write_command(0xAE); // Sleep while configuring and clearing RAM.
    write_command(0xB3, {0xD1}); // Display clock divider and oscillator frequency.
    write_command(0xCA, {PANEL_HEIGHT - 1}); // 1/64 duty.
    write_command(0xA2, {0x00}); // COM offset.
    write_command(0xA1, {0x00}); // Display start line.
    write_command(0xA0, {0x14, 0x11}); // Horizontal addressing, panel remap, dual COM.
    write_command(0xB5, {0x00}); // Disable GPIO inputs.
    write_command(0xAB, {0x01}); // Enable the internal logic regulator.
    write_command(0xB4, {0xA0, 0xB5}); // External VSL.
    write_command(0xC1, {0x7F}); // Default contrast (50%).
    write_command(0xC7, {0x0F}); // Master current scale.
    write_command(0xB9); // Default grayscale table.
    write_command(0xB1, {0x74}); // Reset and first precharge periods.
    write_command(0xD1, {0xA2, 0x20}); // Display enhancement B.
    write_command(0xBB, {0x17}); // Precharge voltage.
    write_command(0xB6, {0x08}); // Second precharge period.
    write_command(0xBE, {0x07}); // VCOMH voltage.
    write_command(0xA6); // Normal display.
    write_command(0xA9); // Disable partial display mode.

    // Clear the panel's columns in both banks, including pixels outside a smaller logical size.
    begin_ram_write(0, PANEL_WIDTH / PIXELS_PER_COLUMN - 1, 0, RAM_ROWS - 1);
    alignas(4) const uint8_t blank[TRANSFER_BUFFER_BYTES] = {};
    for (size_t remaining = PANEL_WIDTH * RAM_ROWS / 2; remaining > 0; remaining -= sizeof(blank)) {
        write_bytes(true, blank, sizeof(blank));
    }
    write_command(0xAF);
    DisplayDriver::set_brightness(DISP_BRIGHTNESS_50);
}

void SSD1322Driver::set_option(DriverOption opt, bool on) {
    Lock lock(mutex);
    switch (opt) {
        case DISP_OPTION_POWER:
            if (spi_device != nullptr) write_command(on ? 0xAF : 0xAE);
            break;
        case DISP_OPTION_VSYNC:
            double_buffering = on;
            break;
    }
}

void SSD1322Driver::set_brightness(Brightness brightness) {
    if (brightness >= DISP_BRIGHTNESS_MAX_INVALID) brightness = DISP_BRIGHTNESS_100;

    static constexpr uint8_t contrast[] = {0x00, 0x40, 0x7F, 0xBF, 0xFF};
    Lock lock(mutex);
    if (spi_device == nullptr) return;
    write_command(0xC1, {contrast[brightness]});
    DisplayDriver::set_brightness(brightness);
}

Brightness SSD1322Driver::get_brightness() {
    Lock lock(mutex);
    return DisplayDriver::get_brightness();
}

void SSD1322Driver::transfer(const std::vector<EGRect> changes, const BackingBuffer * buffer) {
    if (changes.empty() || buffer == nullptr || buffer->data == nullptr ||
        buffer->fmt != EG_FMT_NATIVE ||
        buffer->size.width != size.width || buffer->size.height != size.height) {
        return;
    }

    Lock lock(mutex);
    if (spi_device == nullptr) return;

    for (const EGRect& rect : changes) {
        if (rect.size.width <= 0 || rect.size.height <= 0) continue;

        const int x0 = std::max(0, rect.origin.x);
        const int y0 = std::max(0, rect.origin.y);
        const int x1 = std::min<int64_t>(size.width, int64_t{rect.origin.x} + rect.size.width);
        const int y1 = std::min<int64_t>(size.height, int64_t{rect.origin.y} + rect.size.height);
        if (x0 >= x1 || y0 >= y1) continue;

        if (double_buffering) {
            const int hidden_row_offset = PANEL_HEIGHT - visible_row_offset;
            // The hidden bank may have missed previous dirty rectangles, so refresh the full frame.
            write_region(*buffer, 0, 0, size.width, size.height, hidden_row_offset);
            // Select the completed frame. The SPI connection has no frame-sync input.
            write_command(0xA1, {static_cast<uint8_t>(hidden_row_offset)});
            visible_row_offset = hidden_row_offset;
            return;
        }

        write_region(*buffer, x0, y0, x1, y1, visible_row_offset);
    }
}

void SSD1322Driver::write_region(
    const BackingBuffer& buffer, int x0, int y0, int x1, int y1, int row_offset
) {
    // A RAM column covers four pixels. Repack neighboring pixels from the framebuffer too.
    const int first_column = x0 / PIXELS_PER_COLUMN;
    const int last_column = (x1 - 1) / PIXELS_PER_COLUMN;
    const int first_pixel = first_column * PIXELS_PER_COLUMN;
    const int end_pixel = std::min(size.width, (last_column + 1) * PIXELS_PER_COLUMN);
    const size_t row_bytes = (last_column - first_column + 1) * PIXELS_PER_COLUMN / 2;
    const int stride = (size.height + 7) / 8;

    begin_ram_write(first_column, last_column, y0 + row_offset, y1 + row_offset - 1);
    alignas(4) uint8_t pixels[TRANSFER_BUFFER_BYTES];
    size_t used = 0;
    for (int y = y0; y < y1; ++y) {
        if (used + row_bytes > sizeof(pixels)) {
            write_bytes(true, pixels, used);
            used = 0;
        }
        uint8_t * row = pixels + used;
        std::fill_n(row, row_bytes, 0);
        const uint8_t mask = 0x80 >> (y % 8);
        for (int x = first_pixel; x < end_pixel; ++x) {
            if (buffer.data[x * stride + y / 8] & mask) {
                row[(x - first_pixel) / 2] |= (x % 2 == 0) ? 0xF0 : 0x0F;
            }
        }
        used += row_bytes;
    }
    write_bytes(true, pixels, used);
}

void SSD1322Driver::begin_ram_write(int first_column, int last_column, int first_row, int last_row) {
    write_command(0x15, {
        static_cast<uint8_t>(FIRST_PANEL_COLUMN + first_column),
        static_cast<uint8_t>(FIRST_PANEL_COLUMN + last_column),
    });
    write_command(0x75, {static_cast<uint8_t>(first_row), static_cast<uint8_t>(last_row)});
    write_command(0x5C);
}

void SSD1322Driver::write_command(uint8_t command, std::initializer_list<uint8_t> parameters) {
    write_bytes(false, &command, 1);
    write_bytes(true, parameters.begin(), parameters.size());
}

void SSD1322Driver::write_bytes(bool data, const uint8_t * bytes, size_t count) {
    if (count == 0) return;
    ESP_ERROR_CHECK(gpio_set_level(dc_pin, data));
    while (count > 0) {
        const size_t chunk = std::min(count, max_transfer_bytes);
        spi_transaction_t transaction = {};
        transaction.length = chunk * 8;
        if (chunk <= sizeof(transaction.tx_data)) {
            transaction.flags = SPI_TRANS_USE_TXDATA;
            std::memcpy(transaction.tx_data, bytes, chunk);
        } else {
            transaction.tx_buffer = bytes;
        }
        ESP_ERROR_CHECK(spi_device_polling_transmit(spi_device, &transaction));
        bytes += chunk;
        count -= chunk;
    }
}

}
