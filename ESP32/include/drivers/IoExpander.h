#pragma once

#include <Arduino.h>
#include <array>
#include <cstdint>
#include "config.h"
#include "drivers/MCP23018.h"
#include "game/SensorState.h"

/**
 * Releases the hardware I2C peripheral (`Wire.end()`) and clears an unresponsive
 * or locked I2C bus by clocking SCL 9 cycles followed by a clean STOP condition.
 *
 * @param[in] sdaPin GPIO pin number of the I2C SDA line.
 * @param[in] sclPin GPIO pin number of the I2C SCL line.
 */
void recoverI2CBus(const uint8_t sdaPin, const uint8_t sclPin);

/**
 * High-level input manager coordinating MCP23018 I2C expanders and discrete override inputs.
 */
class IoExpander {
private:
    const uint8_t num_io_exp;
    uint8_t pollTicks = 0;
    std::array<MCP23018, NUM_IO_EXPANDER> io_exp;

public:
    /**
     * Constructs the `IoExpander` instance.
     *
     * @param[in] num_io_exp Number of connected expanders.
     * @param[in] addresses Array of 7-bit I2C addresses for each expander.
     * @param[in] irq_pins Array of GPIO pins connected to the interrupt lines.
     */
    IoExpander(const uint8_t num_io_exp, const uint8_t* const addresses, const uint8_t* const irq_pins);

    ~IoExpander() = default;
    IoExpander(const IoExpander&) = delete;
    IoExpander& operator=(const IoExpander&) = delete;

    /**
     * Initializes all configured MCP23018 I/O expanders and discrete sensor override pins.
     *
     * @return `true` if all expanders initialized successfully, `false` otherwise.
     */
    bool init();

    /**
     * Reads inputs from discrete override pins and expanders signaled via ISR, active INT pin
     * level, or periodic fallback poll into the thread-safe `SensorState`.
     *
     * @param[out] sensorState Target thread-safe sensor state container.
     * @param[in] numFields Number of valid fields to populate.
     *
     * @return `true` if all triggered expander reads succeeded, `false` on bus error.
     */
    bool read(SensorState& sensorState, const uint8_t numFields);

    /**
     * Pulses hardware reset pin and re-initializes all MCP23018 expanders.
     *
     * @return `true` if all expanders re-initialized successfully, `false` otherwise.
     */
    bool resetAndReinit();
};
