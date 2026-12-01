#pragma once

#include <Arduino.h>

/**
 * Initializes WiFi SoftAP, DNS captive portal, LittleFS routes, and WebSocket endpoints.
 */
void initWebInterface();

/**
 * Executes one non-real-time web maintenance cycle: processes DNS queries, manages
 * WebSocket clients, flushes pending highscores/logs, and broadcasts game state/score deltas.
 */
void updateWebInterface();
