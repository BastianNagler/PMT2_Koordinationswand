#include "ioExpander.h"
#include "WebLog.h"

static constexpr uint8_t FALLBACK_POLL_TICKS = 5;

IO_Expander::IO_Expander(const uint8_t num_io_exp, const uint8_t* const addresses, const uint8_t* const irq_pins)
    : num_io_exp(num_io_exp)
{
    for (uint8_t i = 0; i < num_io_exp; i++) {
        io_exp[i] = MCP23018(addresses[i], irq_pins[i]);
    }
}

bool IO_Expander::init() {
    bool allInitialized = true;
    for (uint8_t i = 0; i < num_io_exp; i++) {
        if (io_exp[i].hasExhaustedAttempts()) {
            allInitialized = false;
            continue;
        }
        if (!io_exp[i].init()) {
            allInitialized = false;
        }
    }
    return allInitialized;
}

bool IO_Expander::read(SensorState& sensorState, const uint8_t numFields) {
    // Periodic 50 ms fallback poll and active-high INT level check recover stuck MCP23018 interrupts
    const bool forcePoll = (++pollTicks >= FALLBACK_POLL_TICKS);
    if (forcePoll) {
        pollTicks = 0;
    }

    for (uint8_t i = 0; i < num_io_exp; i++) {
        if (!io_exp[i].isInitialized()) {
            if (io_exp[i].hasExhaustedAttempts()) {
                continue;
            }
            return false;
        }
        const bool byIsr = io_exp[i].needsRead;
        const bool byLvl = (digitalRead(io_exp[i].getInterruptPin()) == HIGH);
        if (byIsr || forcePoll || byLvl) {
            const char* const trigger = byIsr ? "ISR" : (byLvl ? "INT_LVL" : "POLL");
            uint16_t state = 0;
            if (!io_exp[i].read(state)) {
                return false;
            }

            for (uint8_t j = 0; j < NUM_IO_PER_EXPANDER; j++) {
                const uint8_t fieldIndex = static_cast<uint8_t>(i * NUM_IO_PER_EXPANDER + j);
                if (fieldIndex < numFields && fieldIndex != 16) {
                    const bool pressed = (state & (1U << j)) != 0;
                    if (pressed != sensorState.isPressed(fieldIndex)) {
                        WebLog.printf("[INPUT] Box %2u (R%u C%u | Exp %u Pin %2u, 0x%02X) -> %s [trig=%s, raw=0x%04X]\n",
                                      fieldIndex, fieldIndex / NUM_COLUMNS, fieldIndex % NUM_COLUMNS,
                                      i, j, io_exp[i].getI2CAddress(),
                                      pressed ? "PRESSED" : "RELEASED", trigger, state);
                        sensorState.setPressed(fieldIndex, pressed);
                    }
                }
            }
        }
    }
    return true;
}

bool IO_Expander::resetAndReinit() {
    pinMode(IO_EXPANDER_RESET_PIN, OUTPUT);
    digitalWrite(IO_EXPANDER_RESET_PIN, LOW);
    vTaskDelay(pdMS_TO_TICKS(10));
    digitalWrite(IO_EXPANDER_RESET_PIN, HIGH);
    vTaskDelay(pdMS_TO_TICKS(50));

    recoverI2CBus(I2C_SDA_PIN, I2C_SCL_PIN);
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN, I2C_FREQ_HZ);
    Wire.setTimeOut(100);

    return init();
}

void recoverI2CBus(const uint8_t sdaPin, const uint8_t sclPin) {
    Wire.end();
    pinMode(sdaPin, INPUT_PULLUP);
    pinMode(sclPin, INPUT_PULLUP);
    const int sdaBefore = digitalRead(sdaPin);
    const int sclBefore = digitalRead(sclPin);
    pinMode(sclPin, OUTPUT);
    digitalWrite(sclPin, HIGH);

    for (uint8_t i = 0; i < 9; i++) {
        digitalWrite(sclPin, LOW);
        delayMicroseconds(5);
        digitalWrite(sclPin, HIGH);
        delayMicroseconds(5);
    }

    pinMode(sdaPin, OUTPUT);
    digitalWrite(sdaPin, LOW);
    delayMicroseconds(5);
    digitalWrite(sclPin, HIGH);
    delayMicroseconds(5);
    digitalWrite(sdaPin, HIGH);
    delayMicroseconds(5);
    pinMode(sdaPin, INPUT_PULLUP);
    pinMode(sclPin, INPUT_PULLUP);
    const int sdaAfter = digitalRead(sdaPin);
    const int sclAfter = digitalRead(sclPin);
    WebLog.printf("[I2C] Bus recovery (SDA=%u, SCL=%u): levels before=%d/%d -> after=%d/%d\n",
                  sdaPin, sclPin, sdaBefore, sclBefore, sdaAfter, sclAfter);
}
