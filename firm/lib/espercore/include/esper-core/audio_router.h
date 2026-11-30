#pragma once
#include "spdif.h"
#include <esp32-hal-gpio.h>
#include "AudioTools.h"
#define ESPER_AUDIO_BUFFER_SIZE 512
#define ESPER_AUDIO_BUFFER_COUNT 4

namespace Platform {
    enum AudioRoute {
        /// @brief Audio output is disabled on hardware level, using a relay if present
        ROUTE_BYPASS,
        /// @brief Audio output is inactive or not initialized
        ROUTE_NONE_INACTIVE,
        /// @brief Audio output is routed from the CD Drive's SPDIF port to the DAC
        ROUTE_SPDIF_CD_PORT,
        /// @brief Audio output is routed from the ESP32's I2S bus
        ROUTE_INTERNAL_CPU,
        /// @brief Audio output is routed from the external SPDIF IN port
        ROUTE_EXTERNAL_SPDIF,
        /// @brief Audio output is routed from the external Optical In port
        ROUTE_EXTERNAL_OPTICAL,
    };

    enum AudioCapabilityFlags {
        AUDIO_CAPABILITY_NONE = 0,
        /// @brief Set when the board is equipped with a bypass relay
        AUDIO_CAPABILITY_BYPASS_RELAY = 1 << 0,
        /// @brief Set when the board is equipped with a coaxial SPDIF input 
        AUDIO_CAPABILITY_SPDIF_IN = 1 << 1,
        /// @brief Set when the board is equipped with a coaxial SPDIF output
        AUDIO_CAPABILITY_SPDIF_OUT = 1 << 2,
        /// @brief Set when the board is equipped with an optical input
        AUDIO_CAPABILITY_OPTICAL_IN = 1 << 3,
        /// @brief Set when the board is equipped with an optical output
        AUDIO_CAPABILITY_OPTICAL_OUT = 1 << 4,
    };

    class AudioRouter {
        public:
            virtual void activate_route(AudioRoute) = 0;
            virtual AudioStream * get_io_port_nub() = 0;
            virtual void initialize() {}
            virtual void clear_output() {}
            virtual AudioCapabilityFlags get_capabilities() { return AUDIO_CAPABILITY_NONE; }
    };

    class I2SOutputAudioRouter: public AudioRouter {
        public:
            struct I2SBus {
                gpio_num_t mck;
                gpio_num_t bck;
                gpio_num_t lrck;
                gpio_num_t data;
            };
            struct DACBus {
                gpio_num_t unmute;
                gpio_num_t demph;
            };
            I2SOutputAudioRouter(const DACBus dac, const I2SBus i2s);
            AudioStream * get_io_port_nub() override;
            void activate_route(AudioRoute) override;
            void clear_output() override;
        protected:
            AudioRoute current_route = ROUTE_NONE_INACTIVE;
            const DACBus dac_pins;
        private:
            bool bus_active = false;
            const I2SBus i2s_pins;
            I2SStream * _i2s;
            AudioInfo cpuOutputParams = AudioInfo(44100, 2, 16);
            void i2s_bus_release_local();
            void i2s_bus_setup_local_output();
    };

#if (BCONF_AUDIOROUTER_TYPE == AUDIOROUTER_TYPE_WOLFSON_WM8805)
    class WM8805AudioRouter final: public I2SOutputAudioRouter{
    public:
        WM8805AudioRouter(WM8805 * spdif, const DACBus dac, const I2SBus i2s, const gpio_num_t bypass_relay_gpio);

        void initialize() override;
        void activate_route(AudioRoute) override;
        void set_deemphasis(bool);
        AudioCapabilityFlags get_capabilities() override;
    private:
        WM8805 * _spdif;
        const gpio_num_t relay_pin;

        void spdif_set_up_muting_hax();
        void spdif_teardown_muting_hax();

        void set_mute_internal(bool);
        void set_bypass_relay(bool);
    };
#endif

};
