#include "web/WebLog.h"
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

WebLogClass WebLog;

static void writeLineToSerial(const char *const line, const size_t len)
{
    if (line == nullptr || len == 0)
    {
        return;
    }

    const size_t clampedLen = (len < MAX_LOG_LINE_LEN) ? len : (MAX_LOG_LINE_LEN - 1);
    char serialBuf[MAX_LOG_LINE_LEN + 2];
    memcpy(serialBuf, line, clampedLen);
    serialBuf[clampedLen] = '\r';
    serialBuf[clampedLen + 1] = '\n';
    const size_t totalLen = clampedLen + 2;

    if (!Serial || Serial.availableForWrite() >= static_cast<int>(totalLen))
    {
        Serial.write(reinterpret_cast<const uint8_t *>(serialBuf), totalLen);
    }
}

WebLogClass::WebLogClass()
{
    memset(currentLine, 0, sizeof(currentLine));
}

void WebLogClass::init()
{
    std::lock_guard<std::mutex> lock(logMutex);
    // Prebuilt Arduino-ESP32 lacks CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY, so allocate once in PSRAM at boot.
    if (ringBuffer == nullptr)
    {
        ringBuffer = static_cast<char (*)[MAX_LOG_LINE_LEN]>(
            heap_caps_calloc(MAX_LOG_LINES, MAX_LOG_LINE_LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (historySnapshot == nullptr)
    {
        historySnapshot = static_cast<char (*)[MAX_LOG_LINE_LEN]>(
            heap_caps_calloc(MAX_LOG_LINES, MAX_LOG_LINE_LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
}

void WebLogClass::setWebSocket(AsyncWebSocket *const ws)
{
    std::lock_guard<std::mutex> lock(logMutex);
    webSocket = ws;
}

bool WebLogClass::commitCurrentLine(char *const outLine, size_t &outLen)
{
    if (currentLineLen == 0)
    {
        outLen = 0;
        return false;
    }

    currentLine[currentLineLen] = '\0';
    if (ringBuffer != nullptr)
    {
        memcpy(ringBuffer[ringHead], currentLine, currentLineLen + 1);
        ringHead = (ringHead + 1) % MAX_LOG_LINES;
        if (ringCount < MAX_LOG_LINES)
        {
            ringCount++;
        }
    }
    totalLogged++;

    memcpy(outLine, currentLine, currentLineLen + 1);
    outLen = currentLineLen;
    currentLineLen = 0;
    return true;
}

bool WebLogClass::appendChar(const uint8_t c, char *const outLine, size_t &outLen)
{
    outLen = 0;

    if (currentLineLen == 0 && c != '\r' && c != '\n')
    {
        const uint32_t ms = millis();
        const int written = snprintf(currentLine, sizeof(currentLine),
                                     "[%6lu.%03lu] ",
                                     static_cast<unsigned long>(ms / 1000),
                                     static_cast<unsigned long>(ms % 1000));
        if (written > 0 && static_cast<size_t>(written) < sizeof(currentLine))
        {
            currentLineLen = static_cast<size_t>(written);
        }
    }

    if (c == '\n')
    {
        return commitCurrentLine(outLine, outLen);
    }

    if (c != '\r')
    {
        if (currentLineLen + 1 < sizeof(currentLine))
        {
            currentLine[currentLineLen++] = static_cast<char>(c);
        }
        else
        {
            return commitCurrentLine(outLine, outLen);
        }
    }

    return false;
}

size_t WebLogClass::printf(const char *const format, ...)
{
    if (format == nullptr)
    {
        return 0;
    }

    char buf[MAX_LOG_LINE_LEN];
    va_list args;
    va_start(args, format);
    const int written = vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);

    if (written <= 0)
    {
        return 0;
    }

    const bool truncated = (static_cast<size_t>(written) >= sizeof(buf));
    const size_t len = truncated ? (sizeof(buf) - 1) : static_cast<size_t>(written);
    if (truncated && len > 0)
    {
        buf[len - 1] = '\n';
    }

    return write(reinterpret_cast<const uint8_t *>(buf), len);
}

size_t WebLogClass::write(const uint8_t c)
{
    char committedLine[MAX_LOG_LINE_LEN];
    size_t committedLen = 0;

    {
        std::lock_guard<std::mutex> lock(logMutex);
        appendChar(c, committedLine, committedLen);
    }

    if (committedLen > 0)
    {
        writeLineToSerial(committedLine, committedLen);
    }
    return 1;
}

size_t WebLogClass::write(const uint8_t *const buffer, const size_t size)
{
    if (buffer == nullptr || size == 0)
    {
        return 0;
    }

    size_t idx = 0;
    while (idx < size)
    {
        char committedLine[MAX_LOG_LINE_LEN];
        size_t committedLen = 0;

        {
            std::lock_guard<std::mutex> lock(logMutex);
            while (idx < size)
            {
                if (appendChar(buffer[idx++], committedLine, committedLen))
                {
                    break;
                }
            }
        }

        if (committedLen > 0)
        {
            writeLineToSerial(committedLine, committedLen);
        }
    }

    return size;
}

void WebLogClass::flushPendingLogs(const LogSubscriberFilter filter, const void *const context)
{
    AsyncWebSocket *wsTarget = nullptr;
    {
        std::lock_guard<std::mutex> lock(logMutex);
        wsTarget = webSocket;
    }

    if (wsTarget == nullptr || wsTarget->count() == 0)
    {
        std::lock_guard<std::mutex> lock(logMutex);
        lastBroadcastSeq = totalLogged;
        return;
    }

    bool hasSubscriber = false;
    for (AsyncWebSocketClient &client : wsTarget->getClients())
    {
        if (client.status() == WS_CONNECTED && client.queueLen() < 8)
        {
            if (filter == nullptr || filter(client.id(), context))
            {
                hasSubscriber = true;
                break;
            }
        }
    }

    if (!hasSubscriber)
    {
        std::lock_guard<std::mutex> lock(logMutex);
        lastBroadcastSeq = totalLogged;
        return;
    }

    char linesToSend[8][MAX_LOG_LINE_LEN];
    size_t sendCount = 0;

    {
        std::lock_guard<std::mutex> lock(logMutex);
        if (ringBuffer == nullptr || lastBroadcastSeq >= totalLogged)
        {
            lastBroadcastSeq = totalLogged;
            return;
        }

        const size_t pending = totalLogged - lastBroadcastSeq;
        // shortcut: caps burst at 8 lines per 100 ms tick, increase batch size if high-rate logs fall behind
        sendCount = (pending > 8) ? 8 : pending;

        for (size_t i = 0; i < sendCount; ++i)
        {
            const size_t seq = lastBroadcastSeq + i;
            const size_t offsetFromCurrent = totalLogged - 1 - seq;
            if (offsetFromCurrent < ringCount)
            {
                const size_t idx = (ringHead + MAX_LOG_LINES - 1 - offsetFromCurrent) % MAX_LOG_LINES;
                memcpy(linesToSend[i], ringBuffer[idx], MAX_LOG_LINE_LEN);
            }
            else
            {
                linesToSend[i][0] = '\0';
            }
        }
        lastBroadcastSeq += sendCount;
    }

    for (size_t i = 0; i < sendCount; ++i)
    {
        if (linesToSend[i][0] != '\0')
        {
            JsonDocument doc;
            doc["action"] = "log";
            doc["message"] = linesToSend[i];
            String output;
            serializeJson(doc, output);

            for (AsyncWebSocketClient &client : wsTarget->getClients())
            {
                if (client.status() == WS_CONNECTED && client.queueLen() < 8)
                {
                    if (filter == nullptr || filter(client.id(), context))
                    {
                        client.text(output);
                    }
                }
            }
        }
    }
}

String WebLogClass::getLogsJson()
{
    std::lock_guard<std::mutex> historyLock(historyMutex);
    size_t count = 0;

    {
        std::lock_guard<std::mutex> lock(logMutex);
        if (ringBuffer == nullptr || historySnapshot == nullptr)
        {
            return String("{\"action\":\"log_history\",\"logs\":[]}");
        }

        count = ringCount;
        const size_t startIdx = (ringCount < MAX_LOG_LINES) ? 0 : ringHead;

        for (size_t i = 0; i < count; ++i)
        {
            const size_t idx = (startIdx + i) % MAX_LOG_LINES;
            memcpy(historySnapshot[i], ringBuffer[idx], MAX_LOG_LINE_LEN);
        }
    }

    JsonDocument doc;
    doc["action"] = "log_history";
    JsonArray arr = doc["logs"].to<JsonArray>();

    for (size_t i = 0; i < count; ++i)
    {
        if (historySnapshot[i][0] != '\0')
        {
            arr.add(historySnapshot[i]);
        }
    }

    String output;
    serializeJson(doc, output);
    return output;
}
