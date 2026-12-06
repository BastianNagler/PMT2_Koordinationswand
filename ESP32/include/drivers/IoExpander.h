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
 * @param[in] verbose When `true`, logs bus line levels before and after recovery.
 */
void recoverI2CBus(const uint8_t sdaPin, const uint8_t sclPin, const bool verbose = true);

/**
 * High-level input manager coordinating MCP23018 I2C expanders, debouncing, and discrete override inputs.
 */
class IoExpander
{
private:
    const uint8_t num_io_exp;
    uint8_t pollTicks = 0;
    std::array<MCP23018, NUM_IO_EXPANDER> io_exp;
    std::array<bool, NUM_FIELDS> stableStates{};
    std::array<uint8_t, NUM_FIELDS> debounceCounters{};

    void pulseHardwareReset() const;
    bool initExpanders(const bool quiet);
    void seedInitialStates(SensorState &sensorState, const uint8_t numFields);
    bool updateDebouncedField(SensorState &sensorState, const uint8_t fieldIndex, const bool rawPressed);

public:
    /**
     * Constructs the `IoExpander` instance.
     *
     * @param[in] num_io_exp Number of connected expanders.
     * @param[in] addresses Array of 7-bit I2C addresses for each expander.
     * @param[in] irq_pins Array of GPIO pins connected to the interrupt lines.
     */
    IoExpander(const uint8_t num_io_exp, const uint8_t *const addresses, const uint8_t *const irq_pins);

    ~IoExpander() = default;
    IoExpander(const IoExpander &) = delete;
    IoExpander &operator=(const IoExpander &) = delete;

    /**
     * Pulses the shared hardware reset pin, initializes all configured MCP23018 expanders
     * and discrete override pins, and seeds initial debounced sensor states.
     *
     * @param[out] sensorState Target thread-safe sensor state container to seed.
     * @param[in] numFields Number of valid fields to populate.
     *
     * @return `true` if all expanders initialized successfully, `false` otherwise.
     */
    bool init(SensorState &sensorState, const uint8_t numFields);

    /**
     * Reads inputs from discrete override pins and expanders signaled via ISR, active INT pin
     * level, pending debounce window, or periodic fallback poll into `SensorState`.
     *
     * @param[out] sensorState Target thread-safe sensor state container.
     * @param[in] numFields Number of valid fields to populate.
     *
     * @return `true` if healthy expanders were read cleanly (including quiet backoff skips), `false` on bus error.
     */
    bool read(SensorState &sensorState, const uint8_t numFields);

    /**
     * Pulses the hardware reset pin and re-initializes all MCP23018 expanders.
     *
     * @param[in] quiet When `true`, suppresses transient error logging during backoff retries.
     *
     * @return `true` if all expanders re-initialized successfully, `false` otherwise.
     */
    bool resetAndReinit(const bool quiet = false);

    /**
     * Queries whether every configured MCP23018 expander is currently initialized.
     *
     * @return `true` if all expanders are initialized, `false` if any is offline.
     */
    bool areAllInitialized() const;
};
