#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <cstdint>

/**
 * Maximum number of fast connection retry attempts before entering backoff.
 */
inline constexpr uint8_t MAX_CONNECTION_ATTEMPTS = 10;

/**
 * Backoff interval in milliseconds between long-term recovery attempts once fast retries are exhausted.
 */
inline constexpr uint32_t MCP_RECOVERY_INTERVAL_MS = 5000;

/**
 * Low-level register address and bitmask definitions for MCP23018.
 */
namespace MCP23018Registers
{
    inline constexpr uint8_t IODIRA = 0x00;
    inline constexpr uint8_t IPOLA = 0x02;
    inline constexpr uint8_t GPINTENA = 0x04;
    inline constexpr uint8_t DEFVALA = 0x06;
    inline constexpr uint8_t INTCONA = 0x08;
    inline constexpr uint8_t IOCON = 0x0A;
    inline constexpr uint8_t GPPUA = 0x0C;
    inline constexpr uint8_t GPIOA = 0x12;
}

/**
 * Hardware driver for the Microchip MCP23018 16-bit I2C I/O expander.
 */
class MCP23018
{
private:
    uint8_t i2cAddress = 0;
    uint8_t interruptPin = 0;
    uint8_t initAttempts = 0;
    uint32_t lastInitAttemptMs = 0;
    bool initialized = false;
    bool irqAttached = false;
    bool backoffLogged = false;

    void detachIrq();

public:
    /** Flag set by the hardware ISR when a pin state change occurs. */
    volatile bool needsRead = false;

    /**
     * Default constructor required for static array storage.
     */
    MCP23018();

    /**
     * Constructs an MCP23018 instance with specific I2C address and interrupt line.
     *
     * @param[in] i2cAddress 7-bit I2C slave address of the expander.
     * @param[in] interruptPin GPIO pin connected to the expander interrupt line.
     */
    MCP23018(const uint8_t i2cAddress, const uint8_t interruptPin);

    /**
     * Initializes internal MCP23018 configuration registers and attaches the ISR.
     *
     * @param[in] quiet When `true`, suppresses transient connection error logs during periodic backoff retries.
     *
     * @return `true` if initialization succeeded and registers were acknowledged, `false` on bus error.
     */
    bool init(const bool quiet = false);

    /**
     * Marks this expander as uninitialized after a shared hardware reset pulse without clearing backoff counters.
     */
    void markReset();

    /**
     * Reads all 16 input pins (Port A and Port B) over I2C.
     *
     * @param[out] data Target variable for the combined 16-bit pin states.
     *
     * @return `true` if 2 bytes were read successfully, `false` on bus error or timeout.
     */
    bool read(uint16_t &data);

    /**
     * Retrieves the configured I2C address.
     *
     * @return The 7-bit I2C slave address.
     */
    uint8_t getI2CAddress() const
    {
        return i2cAddress;
    }

    /**
     * Retrieves the configured interrupt GPIO pin.
     *
     * @return The interrupt GPIO pin number.
     */
    uint8_t getInterruptPin() const
    {
        return interruptPin;
    }

    /**
     * Checks whether this expander was successfully initialized on the I2C bus.
     *
     * @return `true` if initialized, `false` otherwise.
     */
    bool isInitialized() const
    {
        return initialized;
    }

    /**
     * Checks whether fast retries were exhausted and periodic backoff is active.
     *
     * @return `true` if currently uninitialized in recovery backoff, `false` otherwise.
     */
    bool isInBackoff() const
    {
        return !initialized && initAttempts >= MAX_CONNECTION_ATTEMPTS;
    }

    /**
     * Checks whether this expander is due for a connection or recovery attempt.
     *
     * @param[in] nowMs Current system timestamp in milliseconds from `millis()`.
     *
     * @return `true` if an initialization attempt should be made now, `false` otherwise.
     */
    bool isReadyForRetry(const uint32_t nowMs) const
    {
        return !initialized &&
               (initAttempts < MAX_CONNECTION_ATTEMPTS || (nowMs - lastInitAttemptMs) >= MCP_RECOVERY_INTERVAL_MS);
    }
};
