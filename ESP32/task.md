# Architektur-Refactoring & Aufgabenliste (cWall ESP32-S3)

Dieses Dokument erfasst alle identifizierten architektonischen Schwachstellen, Risiken und Refactoring-Schritte für die cWall Firmware auf dem ESP32-S3.

---

## Übersicht der Phasen

- [x] **Phase 1: Nebenläufigkeit, Thread-Safety & Race Conditions (Kritisch)** *(Abgeschlossen & verifiziert)*
- [x] **Phase 2: Eingabe-Subsystem & Hardware-Treiber (MCP23018 & I2C)** *(Abgeschlossen & verifiziert)*
- [x] **Phase 3: Speicher-Richtlinie & FreeRTOS-Regelkonformität** *(Abgeschlossen & verifiziert)*
- [x] **Phase 4: Game-Engine & Spiellogik-Mängel** *(Abgeschlossen & verifiziert)*
- [x] **Phase 5: Task-Architektur, Prioritäten & Web-Sicherheit** *(Abgeschlossen & verifiziert)*
- [ ] **Phase 6: Speicher-, Logging- & Watchdog-Härtung (Zero-Allocation, IRAM & Anti-Freeze)**
- [ ] **Phase 7: Hardware-, I2C- & LED-Treiber-Resilienz**
- [ ] **Phase 8: Spiellogik- & Persistenz-Absicherung (Edge-Cases & Datensicherheit)**
- [ ] **Phase 9: WebSocket-Thread-Safety, XSS-Schutz & Frontend-Synchronisation**
- [ ] **Phase 10: Software-Architektur, Modul-Schnitt & Übersichtlichkeit**

---

## Phase 1: Nebenläufigkeit, Thread-Safety & Race Conditions (🚨 Kritisch)

Ziel: Vollständige Thread-Sicherheit zwischen allen FreeRTOS-Tasks (`inputTask`, `gameTask`, `ledTask`, `webTask`, `AsyncTCP`). Beseitigung aller Data Races, Mutex-Blockaden und Frame-Tearing.

- [x] **1.1 Lock-Free & atomare Sensor-Zustände (`isPressed` / `sensorBitmask`)**
  - Problem: `volatile bool isPressed[NUM_FIELDS]` wird core-übergreifend von `inputTask` (Core 1) und `gameTask` ohne Memory-Barriers oder atomare Typen zugegriffen (Data Race / Undefined Behavior).
  - Maßnahme: Kapselung in einen atomaren Typ (z. B. `std::atomic<uint32_t>` Bitmaske für alle 32 Felder bzw. thread-sicheren Sensorzustand). Lock-free Zugriff mit Ein-Takt-Instruktionen.
- [x] **1.2 Entkoppeltes Double-Buffering für `LED_Driver`**
  - Problem: `LED_Driver::show()` hält den `led_mutex` für die gesamte Übertragungszeit von `FastLED.show()` (~15,4 ms für 512 LEDs). Dadurch wird `gameTask` blockiert. Zudem sperrt `set_rgb()` den Mutex pro Pixel einzeln, was zu Frame-Tearing (teilweise gerenderten Bildern) führt.
  - Maßnahme: Double-Buffering mit Front- und Back-Buffer implementieren. `gameTask` schreibt ungestört in den Back-Buffer. Bei Frame-Ende (`endFrame()`) wird der Frame unter einem minimalen Lock (< 1 µs) bereitgestellt. `FastLED.show()` liest den Front-Buffer ohne dauerhaften Mutex-Lock.
- [x] **1.3 Kapselung & Thread-Sicherheit von `GameLogic::settings`**
  - Problem: In `WebInterface.cpp` wird aus dem `AsyncTCP`-Task direkt auf `gameInstance.settings.colorP1` etc. ohne `stateMutex` geschrieben. Vorhandenes `GameLogic::setColors()` wurde übergangen.
  - Maßnahme: `settings` in `GameLogic` `private` machen. Vollständige thread-safe Setter (`setColors`, `setGameDurationMs`) und Getter (`getSettingsCopy`, `getGameDurationMs`) bereitstellen.
- [x] **1.4 Thread-sichere Koordination von WebSocket-Broadcasts (`ws.textAll`)**
  - Problem: `ws.textAll()` wird parallel aus `webTask` (`notifyGameStart`, `updateScore`), aus dem `AsyncTCP`-Worker-Task (`onEvent`) und aus `WebLog::flushPendingLogs` aufgerufen. `AsyncWebSocket` ist in ESPAsyncWebServer bei parallelen Task-Aufrufen nicht reentrant.
  - Maßnahme: Mutex-Schutz oder strikte Bündelung der WebSocket-Ausgaben im Kontext des `webTask`.
- [x] **1.5 SoftAP IP, Startup-Reihenfolge & Auto-Reconnect Resilienz**
  - Problem: Nach ESP-Reset lud das Webinterface auf Clients nicht mehr, bis das WLAN manuell getrennt und neu verbunden wurde. Ursachen: (1) `WiFi.softAPConfig` wurde erst *nach* `WiFi.softAP` aufgerufen, wodurch der AP zunächst auf `192.168.4.1` startete und Clients falsche IP-Leases zuteilte, bevor er auf `192.168.1.1` umsprang. (2) Subnetzkonflikt mit Heimroutern auf `192.168.1.1`. (3) Wi-Fi Modem-Sleep und fehlende DNS/Captive-Portal-Prüfungen führten auf Smartphones/Windows zum Verwerfen der Verbindung ("Kein Internet").
  - Maßnahme: Auf Standard-Subnetz `192.168.4.1` umgestellt, `WiFi.softAPConfig()` vor `WiFi.softAP()` platziert, `WiFi.setSleep(false)` und `WiFi.persistent(false)` gesetzt, integrierter `DNSServer` auf Port 53 für Captive-Portal- & Wildcard-Auflösung gestartet und OS-Konnektivitäts-Endpoints (`/generate_204`, etc.) ergänzt.

---

## Phase 2: Eingabe-Subsystem & Hardware-Treiber (MCP23018 & I2C)

Ziel: Robuste und ausfallsichere Hardware-Kommunikation ohne Deadlock-Gefahr bei Bus-Fehlern oder Flankenverlust.

- [x] **2.1 Robuste Interrupt- & Polling-Architektur für MCP23018**
  - Problem: `inputTask` liest Expander nur aus, wenn ein Interrupt per steigender Flanke eingegangen ist (`needsRead`). Geht eine Flanke verloren oder bleibt die INT-Leitung des MCP23018 auf Low hängen (bekannte MCP23018-Silicon-Errata bei Pegelwechsel während Register-Reads), friert die gesamte Eingabe dauerhaft ein.
  - Maßnahme: INT-Pegelprüfung (`digitalRead(irqPin) == ACTIVE`) oder periodischer Watchdog-Read (Fallback-Poll alle 50–100 ms) in `inputTask`, um festhängende Interrupts automatisch freizulesen.
- [x] **2.2 Korrekte I2C Bus-Recovery mit Treiber-Release**
  - Problem: `recoverI2CBus()` toggelt SDA/SCL per Bit-Banging, während der Hardware-I2C-Treiber noch aktiv ist. Danach wird `Wire.begin()` ohne vorheriges `Wire.end()` aufgerufen.
  - Maßnahme: `Wire.end()` vor der Recovery aufrufen, danach sauber neu initialisieren.

---

## Phase 3: Speicher-Richtlinie & FreeRTOS-Regelkonformität

Ziel: Strikte Einhaltung der Zero-Allocation-Richtlinie in Echtzeit-Tasks und sichere Stromversorgung.

- [x] **3.1 Asynchrone Auslagerung von `LittleFS`-Operationen aus `gameTask`**
  - Problem: `GameLogic::handleGameOverState()` ruft `HighscoreManager::save60()` auf, welches `LittleFS.open()` im Echtzeit-Task ausführt. Dies bricht die Richtlinie `ZERO DYNAMIC ALLOCATION` in Echtzeit-Schleifen und blockiert den Task während Flash-Erase/Write-Zyklen.
  - Maßnahme: Highscores im RAM pflegen. Bei neuem Highscore ein Dirty-Flag setzen. Das persistente Schreiben in LittleFS wird an den `webTask` delegiert.
- [x] **3.2 FastLED-Strombegrenzung für 512 WS2812B LEDs**
  - Problem: 512 LEDs bei voller Helligkeit (`MAX_BRIGHTNESS = 255`) ziehen bei Weiß über 25 A (bei Primärfarben > 10 A). Beim `displayWinnerScreen` kann dies zu einem Brownout des ESP32 führen.
  - Maßnahme: Aktivierung von `FastLED.setMaxPowerInVoltsAndMilliamps(5, 60000);`.
- [x] **3.3 Task Watchdog Timer (TWDT) Konfiguration & Überprüfung**
  - Problem: `esp_task_wdt_add(nullptr)` wird ohne Rückgabewert-Prüfung aufgerufen. In ESP-IDF 5.x / Arduino Core 3.x erfordert der TWDT eine saubere Konfigurationsstruktur. Zudem sind `webTask` und `heartbeatTask` nicht registriert.
  - Maßnahme: TWDT-Initialisierung in `setup()` zentral und robust absichern.

---

## Phase 4: Game-Engine & Spiellogik-Mängel

Ziel: Faires Gameplay, Entkopplung von Animationen und Schutz vor Dauerschleifen.

- [x] **4.1 Entkopplung von `RIPPLE_ANIM` vom Spielfluss im Mehrspielermodus**
  - Problem: Wenn Spieler 1 trifft, wechselt `gameState` für 150 ms auf `RIPPLE_ANIM`. In dieser Zeit ist `handlePlayingState` inaktiv, wodurch Treffer von Spieler 2 komplett verschluckt werden.
  - Maßnahme: Ripple-Animationen als parallele visuelle Effekte berechnen, während das Input-Polling für beide Spieler ununterbrochen aktiv bleibt.
- [x] **4.2 Echte Flankenerkennung beim Spielstart**
  - Problem: Im `IDLE`-Zustand startet ein Dauerdruck auf Sensor 0/7/15 nach dem Cooldown sofort ein neues Spiel (Dauerschleife bei klemmendem Taster).
  - Maßnahme: Transition nach `START_ANIM` nur bei steigender Flanke (Vorher `false`, jetzt `true`).
- [x] **4.3 Timeout-Prüfung in allen Spielzuständen**
  - Problem: Die Matchdauer-Prüfung erfolgt nur in `handlePlayingState`. Läuft die Zeit während einer Animation ab, verzögert sich das Spielende.
  - Maßnahme: Einheitliche globale Zeitüberwachung während eines aktiven Matches.

---

## Phase 5: Task-Architektur, Prioritäten & Web-Sicherheit

Ziel: Optimale Scheduling-Hierarchie, Schutz der Core 1 Echtzeit-Tasks vor Netzwerk-Last und Absicherung des gesamten Web-Subsystems vor Überlast.

- [x] **5.1 Harmonisierung der Task-Prioritäten & Core-Isolation**
  - Umgesetzt:
    1. `Input Task` (Prio 4 auf Core 1) - sensorische Echtzeit-Erfassung mit höchster Priorität
    2. `Game Task` (Prio 3 auf Core 1) - Spiellogik & State Machine
    3. `LED Task` (Prio 2 auf Core 1) - Anzeige & Framebuffer-Rendering
    4. `Heartbeat Task` (Prio 1 auf Core 1) - Status-LED
    5. `Web Task` (Prio 1 auf Core 0) - Vollständig physisch auf Core 0 isoliert, TWDT registriert
- [x] **5.2 Absicherung von LittleFS-Dateien & Caching-Schutz**
  - Umgesetzt:
    - Expliziter 403-Forbidden-Schutz für `/highscores.dat`.
    - HTTP 204 No Content Handler für `/favicon.ico` zur Vermeidung unnötiger LittleFS-Dateisuchen.
    - `Cache-Control: public, max-age=86400, immutable` auf allen statischen Web-Dateien (CSS, JS) zur Vermeidung von LittleFS File-Handle Exhaustion bei wiederholten Aufrufen.
    - HTTP Heap-Guard: Bei freiem Heap < 45 KB wird sofort ein HTTP 503 mit `Retry-After: 3` gesendet, um OOM-Crashes abzuwenden.
- [x] **5.3 Schutz vor WebSocket-Überlastung, Client-Reaper & Entkoppelung von WebLog**
  - Umgesetzt:
    - Hard-Cap auf maximal 6 gleichzeitige WebSocket-Clients (`MAX_WS_CLIENTS = 6`).
    - Automatische Evakuierung (Reaper) inaktiver Clients (Timeout > 25 s) oder congesteter Sockets (`queueLen() > 2`).
    - `client->setCloseClientOnQueueFull(true)` und `client->keepAlivePeriod(8)` für alle Verbindungen.
    - Notfall-Reaper bei freiem Heap < 30 KB.
    - Eliminierung von Log-Broadcast-Stürmen: Log-Nachrichten werden nur noch an Clients ausgeliefert, die explizit `/logs.html` geöffnet haben (über `LogSubscriberFilter`). Normale Spieler erhalten 0 Log-Frames.
    - Minimierung der Mutex-Haltedauer in `WebLog::getLogsJson()`: Puffer-Kopie in < 5 µs unter Lock, JSON-Serialisierung komplett außerhalb des Locks.
    - Erweiterung des seriellen TX-Puffers auf 1024 Bytes (`Serial.setTxBufferSize(1024)`).
- [x] **5.4 Single-Page Einstellungs-Modal in `index.html` & Heap-Schwellwert-Kalibrierung**
  - Problem: `index.html` öffnet `config.html` via `window.open('_blank')` in einem separaten Tab. Dadurch entstehen redundante parallele WebSocket- und HTTP-Verbindungen auf dem ESP32 SoftAP, was zu TCP-Socket-Erschöpfung führt.
  - Maßnahme:
    1. Einstellungsansicht als Overlay/Modal direkt in `index.html` integrieren (nutzt den bereits bestehenden WebSocket, 0 zusätzliche TCP-Verbindungen, 0 ms Ladezeit, kein Tab-Chaos auf Smartphones).
    2. `config.js` um Reconnect- und Fehler-Handling ergänzen (als Fallback).

---

## Phase 6: Speicher-, Logging- & Watchdog-Härtung (🚨 Zero-Allocation, IRAM & Anti-Freeze)

Ziel: 100 % Einhaltung der Zero-Allocation-Regel in Echtzeit-Tasks, Freigabe von >120 KB internem SRAM sowie voller Schutz vor USB-CDC-Blockaden und IRAM-Überlauf.

- [x] **6.1 Eliminierung versteckter `malloc()`-Aufrufe in `WebLog::printf` & USB-CDC Blockade-Schutz**
  - Problem: `WebLogClass` erbt `Print::printf()` aus dem Arduino-ESP32-Core, welches ab > 64 Zeichen (z. B. `[INPUT] Box ...` in `inputTask` mit ~84 Zeichen) intern `malloc()`/`free()` im Echtzeit-Task aufruft. Zudem schreibt `WebLog::appendChar()` jedes Zeichen einzeln per `Serial.write()` unter gehaltenem `logMutex`: Bei aktivem `ARDUINO_USB_CDC_ON_BOOT=1` und angeschlossenem USB-Kabel ohne offenen seriellen Monitor kann der USB-CDC-TX-Puffer bis zum Timeout blockieren und `inputTask`/`gameTask` ausbremsen.
  - Maßnahme: Eigenes `WebLogClass::printf()` mit festem Stack-Puffer (`char buf[MAX_LOG_LINE_LEN]`, `vsnprintf`) implementieren, `Serial.setTxTimeoutMs(0)` in `setup()` setzen und `Serial.write()` zeilenweise / nicht-blockierend ausführen.
- [x] **6.2 Auslagerung des `WebLog`-Puffers in PSRAM, Beseitigung des `getLogsJson()` Data Race & Early-Exit**
  - Problem: `ringBuffer[500][128]` (64 KB) und `static char tempBuffer[500][128]` (64 KB) in `WebLog.cpp` belegen zusammen **128 KB (80 %) des gesamten internen `.bss`-SRAMs**, obwohl 8 MB PSRAM vorhanden sind. Zudem wird `getLogsJson()` aus `onEvent()` (`AsyncTCP`-Task) aufgerufen, sodass parallele Aufrufe auf dem ungeschützten `static tempBuffer` ein Data Race verursachen und eine riesige >64-KB-JSON-`String`-Allokation am Stück auslösen. Außerdem serialisiert `flushPendingLogs()` alle 100 ms JSON-Strings auf dem Heap, selbst wenn kein einziger Client `/logs.html` abonniert hat (`ws.count() > 0` durch normale Spieler).
  - Maßnahme: `ringBuffer` per `EXT_RAM_BSS_ATTR` in PSRAM legen, `static tempBuffer` eliminieren (History seiten-/chunkweise oder über PSRAM-Puffer unter sauberer Synchronisation senden) und in `flushPendingLogs()` sofort abbrechen, wenn kein aktiver Log-Subscriber existiert.
- [x] **6.3 Trennung von `release`- / `debug`-Build-Profilen (IRAM bei 100,0 %!) & TWDT-Reaktivierung**
  - Problem: `platformio.ini` erzwingt dauerhaft `build_type = debug` und `-O0`. Dadurch ist das **IRAM zu 100,0 % voll (`16384 / 16384 Bytes`, `0 Bytes` Reserve!)** und Echtzeit-/FastLED-Code läuft um Faktor 3–5 langsamer. Zusätzlich ist die Initialisierung des Task Watchdog Timers (TWDT) in `main.cpp` (Zeilen 100–111) aktuell auskommentiert und `custom_panic_handler` ruft im Exception-Kontext `ws2812Write()` auf (Gefahr eines Double-Faults im Crash-Fall).
  - Maßnahme: `platformio.ini` in ein Standard-Release-Environment (`-O2`, aktiver TWDT mit sauberer Core-Konfiguration) und ein explizites Debug-Environment (`-O0 -g`, ohne TWDT für JTAG-Breakpoints) aufteilen; Panic-Handler auf minimalen ROM-/Register-sicheren Code beschränken.

---

## Phase 7: Hardware-, I2C- & LED-Treiber-Resilienz

Ziel: Deterministischer Hardware-Start nach jedem Reset, Schutz vor EMI-Störimpulsen auf 5V/60A-Leitungen und Vermeidung unnötiger DMA-/Interrupt-Sperr-Zyklen.

- [x] **7.1 Deterministischer MCP23018-Boot-Reset, Dauer-Recovery & Sensor-Entprellung (Debouncing)**
  - Problem:
    1. `IO_EXPANDER_RESET_PIN` (`GPIO 12`) wird beim regulären Booten nie als `OUTPUT` initialisiert (nur im Fehlerfall in `resetAndReinit()`), sodass die MCP23018 nach einem ESP32-Soft-Reset im alten Zustand verbleiben oder `GPIO 12` kurz floatet.
    2. `MCP23018::init()` ruft bei jedem Re-Init `attachInterruptArg()` ohne vorheriges `detachInterrupt()` auf; nach 10 schnellen Fehlversuchen (< 100 ms bei Wackelkontakt/ESD) gibt `hasExhaustedAttempts()` den Expander dauerhaft bis zum nächsten Strom-Reset auf.
    3. Weder die 31 Expander-Kanäle noch der diskrete `SENSOR_16_OVERRIDE_PIN` (`GPIO 18`) besitzen eine Entprellung / Spike-Filterung gegen Kontaktprellen oder kapazitives Übersprechen der 512 schaltenden WS2812B-LEDs.
  - Maßnahme: Aktiven Hardware-Reset-Puls bereits beim Systemstart in `IO_Expander::init()` ausführen, `detachInterrupt()` vor Neu-Registrierung aufrufen, periodischen Langzeit-Recovery-Versuch (z. B. alle 5 s mit Backoff statt permanentem Aufgeben) erlauben, Initialzustand vor Start der `gameTask` einlesen und eine schnelle Entprell-/Spike-Filterung (z. B. 2 konsistente Samples / kurze Release-Haltezeit) ergänzen.
- [x] **7.2 Frame-Delta-Prüfung in `LED_Driver` & blendfreies Schalten von `LED_DATA_EN_PIN`**
  - Problem:
    1. `LED_Driver::commitFrame()` setzt alle 10 ms bedingungslos `needs_refresh = true`, obwohl sich das Bild in `IDLE`, `COOLDOWN` und zwischen Treffern in `PLAYING` über Hunderte Millisekunden nicht ändert. Dadurch feuert `ledTask` permanent 62-mal pro Sekunde `FastLED.show()` **inklusive `ws2812Write(HEARTBEAT_LED_PIN, ...)` (welches während des Bitbangings die CPU-Interrupts sperrt und Wi-Fi-/ISR-Jitter erhöht)**.
    2. `LED_DATA_EN_PIN` (`GPIO 2`) wird erst spät in `ledTask` nach `FastLED.add()` geschaltet, wodurch Boot-Glitches auf den Datenleitungen beim Einschalten als kurzes Aufblitzen der Wand sichtbar werden können.
  - Maßnahme: In `commitFrame()` per `memcmp(front_buffer, back_buffer, ...)` nur bei tatsächlicher Farbänderung (plus optionalem 1-Hz-Sicherheits-Refresh für die WS2812-Streifen) rendern, `ws2812Write` für die Onboard-LED nur bei Änderung von `box0` ausführen und `LED_DATA_EN_PIN` direkt zu Beginn von `setup()` definiert in den sicheren Sperrzustand ziehen, bis der erste schwarze Frame anliegt.

---

## Phase 8: Spiellogik- & Persistenz-Absicherung (Edge-Cases & Datensicherheit)

Ziel: Ausschluss von Zahlenüberläufen, unfairen Mehrfachtreffern und Dateiverlust bei Stromausfall.

- [x] **8.1 Verhinderung des `uint8_t`-Score-Überlaufs (> 255 Punkte) bei langen Spieldauern**
  - Problem: `scoreP1`, `scoreP2` und `HighscoreEntry::score` nutzen `uint8_t` (Maximum `255`), während `applyNewDuration()` Spieldauern bis zu `600 s` (10 Minuten) erlaubt. Ab Treffer 256 springt der Punktestand durch Integer-Wraparound wieder auf `0`.
  - Maßnahme: Umstellung aller Score-Felder, Getter, JSON-Payloads und Highscore-Einträge auf `uint16_t`.
- [x] **8.2 Schutz vor Gratis-Treffern bei gehaltenen oder klemmenden Sensoren während `PLAYING`**
  - Problem: In `handlePlayingState()` wird aktuell auf Pegel (`sensors.isPressed(target)`) statt auf steigende Flanke geprüft. Lehnt sich ein Spieler gleichzeitig auf ein zweites Feld oder klemmt ein Sensor mechanisch auf `HIGH`, wird dieses Feld sofort in 0 ms als Treffer gewertet, sobald der Zufallsgenerator es auswählt.
  - Maßnahme: Treffererkennung in `PLAYING` auf steigende Flanke (`pressed && !prevPressed`) umstellen und aktuell gedrückte Felder bei `set_next_target()` nach Möglichkeit überspringen.
- [x] **8.3 Einheitliche NVS-Persistenz mit Versions-/CRC-Header für Highscores & `GameSettings`**
  - Problem:
    1. `HighscoreManager::flushIfDirty()` öffnet `/highscores.dat` direkt mit `"w"` (sofortiges Truncate auf 0 Byte). Fällt während des Schreibvorgangs der Strom an der Wand aus, sind alle 60s-Highscores gelöscht; zudem fehlt ein Magic-/Versions-/CRC-Header zur Erkennung von Strukturänderungen (z. B. `uint16_t` Score).
    2. Konfigurierte Farben und Spieldauer (`GameSettings`) liegen nur im RAM und gehen bei jedem Ausschalten der Wand verloren.
  - Maßnahme: Einheitliche, stromausfallsichere Persistenz über NVS (`Preferences`) mit Magic-/Version-/CRC32-Header für `HighscoreManager` und den neu ausgelagerten `SettingsManager` (überlebt `uploadfs`, keine HTTP-Exposition).
- [x] **8.4 Konsistente Memory-Order in `SensorState`**
  - Problem: `SensorState` nutzt `std::array<std::atomic<bool>, NUM_FIELDS>` (bewusst ohne 32-/64-Bit-Feldgrenze), mischt dabei aber `memory_order_relaxed` (`setPressed`/`isPressed`) mit `memory_order_release` (`clear`).
  - Maßnahme: `std::array<std::atomic<bool>, NUM_FIELDS>` beibehalten und einheitlich `memory_order_release` (Stores) bzw. `memory_order_acquire` (Loads) verwenden.

---

## Phase 9: WebSocket-Thread-Safety, XSS-Schutz & Frontend-Synchronisation

Ziel: Absturzsichere parallele WebSocket-Nutzung, Schutz vor HTML-Injection im öffentlichen SoftAP-WLAN und exakte Anzeige auf allen Endgeräten.

- [x] **9.1 Vollständige Thread-Synchronisierung aller `AsyncWebSocket`-Operationen**
  - Problem: Während `broadcastWs()` und `pingAll()` durch `wsBroadcastMutex` geschützt sind, greifen `onEvent()` (`AsyncTCP`-Task), `cleanupWebInterface()` (`webTask`) und `WebLog::flushPendingLogs()` (`webTask`) weiterhin ohne gemeinsamen Lock gleichzeitig auf `ws.getClients()`, `client.text()`, `client.close()` und `ws.cleanupClients()` zu. In `ESPAsyncWebServer` ist die interne Client-LinkedList nicht thread-safe und kann bei gleichzeitigem Connect/Disconnect und Broadcast mit `LoadProhibited` abstürzen.
  - Maßnahme: Eingehende WebSocket-Kommandos aus `onEvent()` über eine kleine statische Queue/Flags an `webTask` übergeben bzw. sämtliche Zugriffe auf `ws` und `AsyncWebSocketClient` konsequent unter einem einheitlichen Lock kapseln (ohne Lock-Order-Inversion mit `clientMetaMutex`).
- [x] **9.2 XSS-Schutz bei Spielernamen, Eingabekomfort & eindeutige Tabellen-Zuordnung**
  - Problem:
    1. `script.js` rendert `player.playerName` unescaped via `innerHTML` — jeder Teilnehmer im offenen `"C-Wall"`-WLAN kann HTML/JS-Payloads in die Highscore-Liste injizieren.
    2. Beim Eintrag eines neuen Highscores wird `"Insert Name"` als Text in das `<input>`-Feld kopiert (Spieler müssen erst 11 Zeichen löschen; zudem Tippfehler `.innerHtml` in `script.js`), und jeder Client kann jederzeit beliebige fremde Plätze überschreiben.
    3. `set name` in `WebInterface.cpp` prüft `gameInstance.getGameDurationMs() == 60000` zum Sendezeitpunkt statt der Dauer des tatsächlich gespielten Matches — wird zwischenzeitlich die Zeit geändert, landet der Name in der falschen Tabelle.
  - Maßnahme: Rendering in `script.js` strikt über `textContent` umsetzen, Namen serverseitig bereinigen, `"Insert Name"` im Formular automatisch leeren, `isDefaultTime` im `set name`-Request vom beendeten Spiel übernehmen und optional das Überschreiben bereits vergebener Namen absichern.
- [x] **9.3 Korrekte „Letztes Spiel“-Anzeige nach Reconnect, Drift-freier Timer & DOM-Cap in `logs.html`**
  - Problem:
    1. `buildGameOverJson()` überträgt weder `mode` (`single`/`multi`) noch ein `hasPlayedGame`-Flag. Dadurch zeigt ein neu verbundener Browser direkt nach ESP-Boot fälschlich `"Singleplayer: 0 Punkte"` statt `"Noch kein Spiel gespielt"` und nach einem Multiplayer-Spiel nach Seiten-Reload fälschlich `"Singleplayer: X Punkte"`.
    2. Der Browser-Timer in `script.js` zählt per `setInterval(..., 1000)` herunter und driftet auf Smartphones bei kurzem Display-Dimmen oder Tab-Wechsel hinter die echte ESP32-Zeit zurück.
    3. `logs.js` hängt unbegrenzt DOM-Knoten an `#log-container` an (Speicherwachstum im Browser bei Dauerbetrieb).
  - Maßnahme: `mode` und `hasPlayedGame` in `buildGameOverJson()` aufnehmen, Countdown im Browser wanduhrbasiert über `Date.now()` berechnen und `#log-container` in `logs.js` auf z. B. maximal 500 Einträge begrenzen.

---

## Phase 10: Software-Architektur, Modul-Schnitt & Übersichtlichkeit

Ziel: Klare Schichtentrennung (`drivers/`, `game/`, `web/`), einheitliche Namenskonventionen, Wegfall doppelter Dateien und Reduktion von `main.cpp` auf reines Task-Wiring.

- [x] **10.1 Kapselung von Hardware-Errata & Web-State-Diffing (Entschlackung von `main.cpp`)**
  - Problem: `main.cpp` enthält Hardware-Details für Feld 16 (`SENSOR_16_OVERRIDE_PIN`), während `ioExpander.cpp` passend dazu `fieldIndex != 16` hartcodiert. Zudem verfolgt `webTask` in `main.cpp` manuell `lastGameState` und `lastScoreP1/P2`, um Broadcasts auszulösen.
  - Maßnahme: Das Feld-16-Errata vollständig in das Eingabe-Modul (`IoExpander` / `WallInput`) ziehen und das State-/Score-Diffing in `WebInterface::update()` kapseln, sodass `main.cpp` nur noch Setup und FreeRTOS-Tasks startet.
  - Das Feld-16-Errata sollte allerdings möglichst einfach zu löschen sein, falls die Hardware noch gefixt wird.
- [x] **10.2 Trennung von Spielregeln (`GameLogic`) und LED-Effekten (`GameRenderer`)**
  - Problem: `GameLogic.cpp` mischt die Spiel-State-Machine und Trefferlogik mit Pixel-/Farbmathematik (Ripple-Wellenfront, Alpha-Fade, Countdown-Zeilen, Winner-Screen, Idle-Blinken).
  - Maßnahme: Einen schlanken, zustandslosen `GameRenderer` (Zero-Allocation) abspalten, der aus dem Spielzustand den `LED_Driver`-Backbuffer zeichnet.
- [x] **10.3 Klassen-Kapselung von `WebInterface` & Auslagerung von `WebProtocol`**
  - Problem: `WebInterface.cpp` (~580 Zeilen) nutzt freie Funktionen sowie `extern GameLogic gameInstance;` und mischt SoftAP-/DNS-Setup, Client-/Heap-Reaper, HTTP-Routen und die gesamte JSON-Serialisierung/`strcmp`-Kommando-Auswertung.
  - Maßnahme: `WebInterface` als Klasse mit expliziten Konstruktor-Referenzen (`GameLogic&`, `WebLogClass&`) umbauen und das JSON-Protokoll in `WebProtocol` auslagern.
- [x] **10.4 Eliminierung der doppelten Konfigurations-UI (`config.html`, `config.js`, `config.css`)**
  - Problem: Alle Einstellungsfelder und WebSocket-Handler müssen aktuell doppelt im Single-Page-Modal (`index.html`/`script.js`/`style.css`) und in den separaten `config.*`-Dateien gepflegt werden.
  - Maßnahme: `data/config.html`, `data/config.js` und `data/config.css` löschen und Aufrufe von `/config.html` auf `/?settings=1` umleiten (öffnet direkt das Modal).
- [x] **10.5 Einheitliche `PascalCase`-Dateinamen & 3-Schichten-Ordnerstruktur (`drivers/`, `game/`, `web/`)**
  - Problem: Inkonsistente Datei- vs. Klassennamen (`leds.h` -> `LED_Driver`, `ioExpander.h` -> `IO_Expander`, `heartbeat.h` -> `HeartbeatLED`) sowie flache Vermischung von Echtzeit-Code (0 Heap) und Web-Code (Core 0).
  - Maßnahme: Dateinamen an Klassennamen angleichen (`LedDriver`, `IoExpander`, `HeartbeatLed`) und unter `include/` sowie `src/` in `drivers/`, `game/` und `web/` gliedern.
- [x] **10.6 Zentralisierung verstreuter Spiel- und Netzwerk-Konstanten in `config.h`**
  - Problem: Werte wie `60000` (Standard-Matchdauer), Starttaster (`0`, `7`, `15`), Abbruch-Kombination (`{0, 1, 2, 3}`) und SoftAP-Zugangsdaten sind über mehrere `.cpp`-Dateien verteilt.
  - Maßnahme: Alle System-, Spielregel- und AP-Konstanten benannt (`DEFAULT_MATCH_DURATION_MS`, `WIFI_AP_SSID` etc.) zentral in `config.h` bündeln.

---

## Phase 11: Visuelles Feedback, Idle-Verhalten & Spielmodi

Ziel: Visuell ansprechender Standby-Modus bei längerer Inaktivität, klares Zeit-Feedback an der Wand und Erweiterung des Spielspaßes.

- [ ] **11.1 Zeitgesteuerte Idle-Animation mit Abbruch per Tipp zur Spielmodus-Wahl**
  - Problem: Im `IDLE`-Zustand blinken dauerhaft nur die Startfelder (`Box 0`, `7`, `15`), wenn über längere Zeit kein Spiel gestartet wird.
  - Maßnahme:
    1. Konfigurierbare Wartezeit (`IDLE_ANIM_TIMEOUT_MS` in `config.h`) ab Eintritt in `IDLE` bzw. letzter Benutzerinteraktion erfassen.
    2. Nach Ablauf der Wartezeit (sofern kein Auto-Start greift) in `GameRenderer` eine laufende Standby-/Idle-Animation auf der Matrix abspielen.
    3. Sobald ein beliebiges Sensorfeld angetippt wird (steigende Flanke, um gehaltene/klemmende Sensoren zu ignorieren), die Animation sofort abbrechen, den Timer zurücksetzen und wieder die reguläre Spielmodus-Wahl (`Box 0` = Singleplayer, `Box 7`/`15` = Multiplayer) anzeigen (ohne den Tipp direkt als Spielstart zu werten).
- [ ] **11.2 `AUTO_START_GAME` standardmäßig deaktivieren (`false` in `config.h`)**
  - Problem: Bei `AUTO_START_GAME = true` startet die Wand im Leerlauf jede Minute automatisch ein 60-s-Spiel ins Leere, setzt `hasPlayedGame = true` (`"Singleplayer: 0 Punkte"`) und verhindert die normale Nutzung der Idle-Animation.
  - Maßnahme: `AUTO_START_GAME` als Default auf `false` setzen; für Messe-/Demo-Betrieb bleibt Auto-Start weiterhin im Einstellungs-Modal aktivierbar.
- [ ] **11.3 Visueller Endspurt-Hinweis in den letzten 3–5 Sekunden**
  - Problem: Spieler blicken während eines laufenden Spiels auf die Wand statt aufs Smartphone und bemerken das Spielende erst abrupt.
  - Maßnahme: In `GameRenderer::renderPlaying()` in den letzten 3–5 Sekunden ein klares visuelles Signal einblenden (z. B. kurzes Pulsieren des Zielfelds oder dezentes Aufblitzen der Eckfelder).

---

## Phase 12: Spielfluss-Fixes, Absicherung & Web-Bedienung

Ziel: Saubere Behandlung verbleibender Edge-Cases im Spielablauf, Schutz vor Fehlbedienung im offenen WLAN und komfortable Steuerung über das Web-UI.

- [x] **12.1 Sauberer Spielabbruch (`Box 0+1+2+3`) ohne Highscore-Wertung & ohne 5-s-Cooldown**
  - Problem: In `GameLogic::run()` wechselt `isGameAbortRequested()` in `GAME_OVER`. Dadurch wird ein abgebrochenes Spiel (auch während `START_ANIM`) fälschlich in die Highscores eingetragen, setzt `hasPlayedGame = true` und blockiert 5 s im `COOLDOWN`.
  - Maßnahme: Bei Abbruch ohne Highscore-Eintrag direkt (oder nach kurzem rotem Bestätigungsblinken) mit synchronisierten `prevStart0/7/15` nach `IDLE` wechseln und Clients aktualisieren.
- [x] **12.2 Synchroner Browser-Timer bei Reconnect während `START_ANIM`**
  - Problem: `WebInterface::sendStateToClient()` sendet bei `state == START_ANIM` bereits `"start game"` mit voller Spieldauer, wodurch der Browser-Countdown bis zu 2 s vor dem eigentlichen Spielstart anläuft.
  - Maßnahme: `"start game"` beim Reconnect erst ab `state == PLAYING` senden (während `START_ANIM` folgt ohnehin kurz darauf der synchrone Broadcast für alle Clients).
- [x] **12.3 Einstellbare LED-Helligkeit (`brightness`) im Einstellungs-Modal**
  - Problem: `MAX_BRIGHTNESS = 255` ist fest eincompiliert — in dunklen Räumen zu grell und stromintensiv, bei Tageslicht dagegen nötig.
  - Maßnahme: Helligkeit (z. B. 10–100 %) in `GameSettings` / `SettingsManager` (NVS-persistent) aufnehmen, per Slider im Modal steuerbar machen und in `LedDriver` live anwenden (`FastLED.setBrightness()`).
- [x] **12.4 Remote-Start & Spielabbruch über das Web-UI**
  - Ziel: Betreuer können Spiele direkt vom Tablet/Handy starten oder abbrechen — und Entwickler können das komplette Spiel ohne angeschlossene MCP23018-Hardware testen.
  - Maßnahme: WebSocket-Kommandos (`start_single`, `start_multi`, `abort_game`) in `WebProtocol` / `GameLogic` ergänzen und im Admin-/Steuerungsbereich des Web-UI einbinden.
- [x] **12.5 Live-Verbindungsstatus-Anzeige (Online / Reconnecting) im Web-UI**
  - Problem: Bricht die WLAN-/WebSocket-Verbindung ab, wirkt die Seite eingefroren, da der Status nur in `console.log` erscheint.
  - Maßnahme: Kleinen Status-Indikator (grün = verbunden, orange/rot = verbindet neu…) im Header von `index.html` anzeigen.

---

## Phase 13: Diagnose, Wartung & Code-Hygiene

Ziel: Schnelle Fehlersuche direkt an der aufgebauten Wand, kabellose Updates im verbauten Zustand und einheitlicher Code-Stil.

- [ ] **13.1 Hardware- & Sensor-Diagnoseansicht (4×8 Live-Grid & LED-Einzeltest)**
  - Problem: Klemmende Taster, Verdrahtungsfehler oder I2C-/Expander-Ausfälle sind bisher nur alle 5 s als Hex-Maske (`Sensors=0x...`) im Text-Log erkennbar.
  - Maßnahme: Kompakte 4×8-Live-Matrix im Web-UI (z. B. im Diagnose-/Log-Bereich), die gedrückte/klemmende Felder und den Expander-Status (`Err=0/1`) grafisch anzeigt.
  - Im selben Fenster sollte man die Felder drücken können um das Testen ohne Hardware zu simulieren.
