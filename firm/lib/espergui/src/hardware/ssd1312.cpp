#include <esper-gui/hardware/ssd1312.h>
#include <esper-core/lock.h>

#include <algorithm>
#include <esp_err.h>

namespace Graphics::Hardware {

SSD1312Driver::SSD1312Driver(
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
    if (size.width <= 0 || size.width > CONTROLLER_WIDTH ||
        size.height < 16 || size.height > CONTROLLER_HEIGHT || size.height % PAGE_HEIGHT != 0 ||
        frequency_hz <= 0 || frequency_hz > MAX_SPI_FREQUENCY_HZ) {
        ESP_ERROR_CHECK(ESP_ERR_INVALID_ARG);
    }
    ESP_ERROR_CHECK(mutex != nullptr ? ESP_OK : ESP_ERR_NO_MEM);
}

SSD1312Driver::~SSD1312Driver() {
    if (spi_device != nullptr) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(spi_bus_remove_device(spi_device));
    }
    if (owns_spi_bus) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(spi_bus_free(spi_host));
    }
    vSemaphoreDelete(mutex);
}

void SSD1312Driver::initialize() {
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
        .max_transfer_sz = CONTROLLER_WIDTH,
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

    // The 1.71-inch 128x32 glass uses alternating SEG outputs and a
    // 48-line COM offset with the controller scanning all 64 COM outputs.
    // https://github.com/olikraus/u8g2/blob/master/csrc/u8x8_d_ssd1312.c
    const bool panel_128x32 = size.width == CONTROLLER_WIDTH && size.height == 32;
    const uint8_t multiplex_ratio = static_cast<uint8_t>(
        (panel_128x32 ? CONTROLLER_HEIGHT : size.height) - 1
    );
    const uint8_t display_offset = panel_128x32 ? 0x30 : 0x00;
    const uint8_t segment_remap = panel_128x32 ? 0xA1 : 0xA0;
    const uint8_t segment_configuration = panel_128x32 ? 0x10 : 0x00;

    const uint8_t commands[] = {
        0xAE, // Display off during setup.
        0xD5, 0x80, // Default oscillator and clock divider.
        0xA8, multiplex_ratio,
        0xD3, display_offset,
        0x40, // Start at RAM row 0.
        0x20, 0x02, // Page addressing mode.
        segment_remap,
        0xC0, // Scan COM outputs in order.
        0xDA, segment_configuration,
        0x81, 0x7F, // Default contrast.
        0xD9, 0x22, // Default pre-charge periods.
        0xDB, 0x20, // Default VCOMH deselect level.
        0xA4, // Display RAM contents.
        0xA6, // Normal pixel polarity.
    };
    write_bytes(false, commands, sizeof(commands));

    const uint8_t blank[CONTROLLER_WIDTH] = {};
    for (int page = 0; page < CONTROLLER_HEIGHT / PAGE_HEIGHT; ++page) {
        write_page(page, 0, blank, sizeof(blank));
    }
    set_power(true);
    DisplayDriver::set_brightness(DISP_BRIGHTNESS_50);
}

void SSD1312Driver::set_option(DriverOption opt, bool on) {
    Lock lock(mutex);
    switch (opt) {
        case DISP_OPTION_POWER:
            if (spi_device != nullptr) set_power(on);
            break;
        case DISP_OPTION_VSYNC:
            double_buffering = on && size.height <= CONTROLLER_HEIGHT / 2;
            break;
    }
}

void SSD1312Driver::set_power(bool on) {
    if (on) {
        const uint8_t commands[] = {0x8D, 0x12, 0xAF};
        write_bytes(false, commands, sizeof(commands));
    } else {
        const uint8_t commands[] = {0xAE, 0x8D, 0x10};
        write_bytes(false, commands, sizeof(commands));
    }
}

void SSD1312Driver::set_brightness(Brightness brightness) {
    if (brightness >= DISP_BRIGHTNESS_MAX_INVALID) brightness = DISP_BRIGHTNESS_100;

    static constexpr uint8_t contrast[] = {0x01, 0x40, 0x7F, 0xBF, 0xFF};
    const uint8_t commands[] = {0x81, contrast[brightness]};
    Lock lock(mutex);
    if (spi_device == nullptr) return;
    write_bytes(false, commands, sizeof(commands));
    DisplayDriver::set_brightness(brightness);
}

Brightness SSD1312Driver::get_brightness() {
    Lock lock(mutex);
    return DisplayDriver::get_brightness();
}

void SSD1312Driver::transfer(const std::vector<EGRect> changes, const BackingBuffer * buffer) {
    if (changes.empty() || buffer == nullptr || buffer->data == nullptr ||
        buffer->fmt != EG_FMT_NATIVE ||
        buffer->size.width != size.width || buffer->size.height != size.height) {
        return;
    }

    Lock lock(mutex);
    if (spi_device == nullptr) return;

    bool dirty[CONTROLLER_HEIGHT / PAGE_HEIGHT][CONTROLLER_WIDTH] = {};
    for (const EGRect& rect : changes) {
        if (rect.size.width <= 0 || rect.size.height <= 0) continue;

        const int x0 = std::max(0, rect.origin.x);
        const int y0 = std::max(0, rect.origin.y);
        const int x1 = std::min<int64_t>(size.width, int64_t{rect.origin.x} + rect.size.width);
        const int y1 = std::min<int64_t>(size.height, int64_t{rect.origin.y} + rect.size.height);
        if (x0 >= x1 || y0 >= y1) continue;

        if (double_buffering) {
            transfer_hidden_frame(*buffer);
            return;
        }

        for (int page = y0 / PAGE_HEIGHT; page <= (y1 - 1) / PAGE_HEIGHT; ++page) {
            std::fill(dirty[page] + x0, dirty[page] + x1, true);
        }
    }

    const int pages = size.height / PAGE_HEIGHT;
    for (int page = 0; page < pages; ++page) {
        int x = 0;
        while (x < size.width) {
            while (x < size.width && !dirty[page][x]) ++x;
            const int first = x;
            while (x < size.width && dirty[page][x]) ++x;
            if (x > first) transfer_span(*buffer, page, visible_page_offset, first, x);
        }
    }
}

void SSD1312Driver::transfer_hidden_frame(const BackingBuffer& buffer) {
    const int pages = size.height / PAGE_HEIGHT;
    const int hidden_page_offset = visible_page_offset == 0 ? pages : 0;

    // Refresh the entire hidden frame because its contents may predate the latest dirty rectangles.
    for (int page = 0; page < pages; ++page) {
        transfer_span(buffer, page, hidden_page_offset, 0, size.width);
    }

    // The start-line command selects the completed frame at the configured COM offset.
    const uint8_t start_line = static_cast<uint8_t>(0x40 | (hidden_page_offset * PAGE_HEIGHT));
    write_bytes(false, &start_line, 1);
    visible_page_offset = hidden_page_offset;
}

void SSD1312Driver::transfer_span(
    const BackingBuffer& buffer, int page, int page_offset, int first, int end
) {
    const int stride = size.height / PAGE_HEIGHT;
    uint8_t pixels[CONTROLLER_WIDTH];
    for (int x = first; x < end; ++x) {
        // EsperGUI stores columns with the top pixel in bit 7. GDDRAM starts at bit 0.
        pixels[x - first] = reverse_bits(buffer.data[x * stride + page]);
    }
    write_page(page + page_offset, first, pixels, end - first);
}

uint8_t SSD1312Driver::reverse_bits(uint8_t value) {
    value = static_cast<uint8_t>((value >> 4) | (value << 4));
    value = static_cast<uint8_t>(((value & 0xCC) >> 2) | ((value & 0x33) << 2));
    return static_cast<uint8_t>(((value & 0xAA) >> 1) | ((value & 0x55) << 1));
}

void SSD1312Driver::write_page(int page, int column, const uint8_t * pixels, size_t count) {
    const uint8_t commands[] = {
        static_cast<uint8_t>(0xB0 | page),
        static_cast<uint8_t>(column & 0x0F),
        static_cast<uint8_t>(0x10 | (column >> 4)),
    };
    write_bytes(false, commands, sizeof(commands));
    write_bytes(true, pixels, count);
}

void SSD1312Driver::write_bytes(bool data, const uint8_t * bytes, size_t count) {
    ESP_ERROR_CHECK(gpio_set_level(dc_pin, data));
    while (count > 0) {
        const size_t chunk = std::min(count, max_transfer_bytes);
        spi_transaction_t transaction = {};
        transaction.length = chunk * 8;
        transaction.tx_buffer = bytes;
        ESP_ERROR_CHECK(spi_device_polling_transmit(spi_device, &transaction));
        bytes += chunk;
        count -= chunk;
    }
}

}
