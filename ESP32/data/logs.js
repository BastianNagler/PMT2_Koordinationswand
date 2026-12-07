var gateway = `ws://${window.location.hostname}/ws`;
var websocket;
var MAX_LOG_DOM_ENTRIES = 500;
var sensorCells = [];
var currentSimStates = [];
var heldPointerFields = {};

window.addEventListener('load', onload);

function onload(event) {
    initWebSocket();
}

function initWebSocket() {
    console.log('Connect to WebSocket...');
    websocket = new WebSocket(gateway);
    websocket.onopen = onOpen;
    websocket.onclose = onClose;
    websocket.onmessage = onMessage;
}

function onOpen(event) {
    console.log('Connection established');
    addLogLine("--- Connected to cWall ---");
    // Request log history and initial diagnostic snapshot
    websocket.send(JSON.stringify({ action: "get_logs" }));
}

function onClose(event) {
    console.log('Connection closed. Attempting to reconnect...');
    heldPointerFields = {};
    addLogLine("--- Connection closed, attempting to reconnect... ---");
    setTimeout(initWebSocket, 2000);
}

function onMessage(event) {
    try {
        var myObj = JSON.parse(event.data);

        if (myObj.action) {
            if (myObj.action === "log") {
                addLogLine(myObj.message);
            } else if (myObj.action === "log_history") {
                if (myObj.logs && Array.isArray(myObj.logs)) {
                    clearLogs();
                    addLogLine("--- Connected to cWall ---");
                    myObj.logs.forEach(function(log) {
                        addLogLine(log);
                    });
                    addLogLine("--- End of History ---");
                }
            } else if (myObj.action === "diag_state") {
                updateDiagnostics(myObj);
            }
        }
    } catch (e) {
        // Not a JSON message or parse error
    }
}

function sendSimSensor(field, pressed) {
    if (websocket && websocket.readyState === WebSocket.OPEN) {
        websocket.send(JSON.stringify({ action: "sim_sensor", field: field, pressed: pressed }));
    }
}

function clearSimulatedSensors() {
    heldPointerFields = {};
    if (websocket && websocket.readyState === WebSocket.OPEN) {
        websocket.send(JSON.stringify({ action: "sim_clear" }));
    }
}

function sendDiagAction(action) {
    if (websocket && websocket.readyState === WebSocket.OPEN) {
        websocket.send(JSON.stringify({ action: action }));
    }
}

function ensureSensorGrid(rows, cols) {
    var grid = document.getElementById('sensor-grid');
    if (!grid) return;

    var total = rows * cols;
    if (sensorCells.length === total) return;

    grid.textContent = '';
    grid.style.gridTemplateColumns = `repeat(${cols}, minmax(36px, 1fr))`;
    sensorCells = [];
    currentSimStates = [];

    for (var i = 0; i < total; i++) {
        (function(fieldIdx) {
            var cell = document.createElement('div');
            cell.className = 'sensor-cell';

            var numSpan = document.createElement('span');
            numSpan.textContent = String(fieldIdx);
            cell.appendChild(numSpan);

            var tagSpan = document.createElement('span');
            tagSpan.className = 'sensor-tag';
            cell.appendChild(tagSpan);

            cell.addEventListener('pointerdown', function(ev) {
                ev.preventDefault();
                var holdMode = document.getElementById('simHoldMode');
                if (holdMode && holdMode.checked) {
                    sendSimSensor(fieldIdx, !currentSimStates[fieldIdx]);
                } else {
                    heldPointerFields[fieldIdx] = true;
                    sendSimSensor(fieldIdx, true);
                }
            });

            var releaseHandler = function() {
                if (heldPointerFields[fieldIdx]) {
                    delete heldPointerFields[fieldIdx];
                    sendSimSensor(fieldIdx, false);
                }
            };
            cell.addEventListener('pointerup', releaseHandler);
            cell.addEventListener('pointercancel', releaseHandler);
            cell.addEventListener('pointerleave', releaseHandler);

            grid.appendChild(cell);
            sensorCells.push({ cell: cell, tag: tagSpan });
            currentSimStates.push(false);
        })(i);
    }
}

function updateDiagnostics(diag) {
    var stateBadge = document.getElementById('diagGameState');
    if (stateBadge && diag.state) {
        stateBadge.textContent = `State: ${diag.state}`;
    }

    var errBadge = document.getElementById('diagExpanderStatus');
    if (errBadge && diag.err !== undefined) {
        errBadge.classList.remove('err-ok', 'err-fail');
        if (diag.err) {
            errBadge.classList.add('err-fail');
            errBadge.textContent = 'I2C: FEHLER';
        } else {
            errBadge.classList.add('err-ok');
            errBadge.textContent = 'I2C: OK';
        }
    }

    var rows = diag.rows || 4;
    var cols = diag.cols || 8;
    ensureSensorGrid(rows, cols);

    var hwStr = diag.hw || '';
    var simStr = diag.sim || '';
    var colors = Array.isArray(diag.colors) ? diag.colors : [];

    for (var i = 0; i < sensorCells.length; i++) {
        var entry = sensorCells[i];
        var hwPressed = hwStr.charAt(i) === '1';
        var simPressed = simStr.charAt(i) === '1';
        currentSimStates[i] = simPressed;

        entry.cell.classList.toggle('hw-pressed', hwPressed);
        entry.cell.classList.toggle('sim-pressed', simPressed);

        if (hwPressed && simPressed) {
            entry.tag.textContent = 'HW+SIM';
        } else if (hwPressed) {
            entry.tag.textContent = 'HW';
        } else if (simPressed) {
            entry.tag.textContent = 'SIM';
        } else {
            entry.tag.textContent = '';
        }

        var rgb = colors[i] || 0;
        var r = (rgb >> 16) & 0xFF;
        var g = (rgb >> 8) & 0xFF;
        var b = rgb & 0xFF;
        if (rgb === 0) {
            entry.cell.style.backgroundColor = '#0d0d0d';
            entry.cell.style.color = '#ccc';
        } else {
            entry.cell.style.backgroundColor = `rgb(${r}, ${g}, ${b})`;
            var luminance = (0.299 * r) + (0.587 * g) + (0.114 * b);
            entry.cell.style.color = (luminance > 140) ? '#111' : '#fff';
        }
    }
}

function addLogLine(message) {
    var container = document.getElementById('log-container');
    if (!container) return;

    var el = document.createElement('div');
    el.className = 'log-entry';
    el.textContent = message;
    container.appendChild(el);

    while (container.childElementCount > MAX_LOG_DOM_ENTRIES) {
        container.removeChild(container.firstElementChild);
    }

    var autoScroll = document.getElementById('auto-scroll');
    if (autoScroll && autoScroll.checked) {
        container.scrollTop = container.scrollHeight;
    }
}

function clearLogs() {
    var container = document.getElementById('log-container');
    if (container) {
        container.innerHTML = '';
    }
}
