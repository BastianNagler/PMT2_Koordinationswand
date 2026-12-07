/* WEB SOCKET */
var gateway = `ws://${window.location.hostname}/ws`;
var websocket;
var reconnectTimer = null;

var timerInterval = null;
var timerEndTimeMs = 0;

var selectedHighscore;
var currentHighscoreIsDefaultTime = true;

window.addEventListener('load', onload);
document.addEventListener('visibilitychange', function() {
    if (!document.hidden && timerInterval) {
        updateTimerDisplay();
    }
});
window.addEventListener('keydown', function(event) {
    if (event.key === 'Escape') {
        closeSettingsModal();
    }
});

function onload(event) {
    initWebSocket();
    var params = new URLSearchParams(window.location.search);
    if (params.get('settings') === '1') {
        openSettingsModal();
        if (window.history && window.history.replaceState) {
            window.history.replaceState({}, '', window.location.pathname);
        }
    }
}

function setConnectionStatus(state) {
    var badge = document.getElementById('wsStatusBadge');
    var label = document.getElementById('wsStatusText');
    if (!badge || !label) return;

    badge.classList.remove('status-connected', 'status-connecting', 'status-reconnecting');
    if (state === 'connected') {
        badge.classList.add('status-connected');
        label.textContent = 'Verbunden';
    } else if (state === 'reconnecting') {
        badge.classList.add('status-reconnecting');
        label.textContent = 'Verbinde neu...';
    } else {
        badge.classList.add('status-connecting');
        label.textContent = 'Verbinde...';
    }
}

function initWebSocket() {
    if (reconnectTimer) {
        clearTimeout(reconnectTimer);
        reconnectTimer = null;
    }
    setConnectionStatus('connecting');
    console.log('Verbinde mit WebSocket...');
    websocket = new WebSocket(gateway);
    websocket.onopen = onOpen;
    websocket.onclose = onClose;
    websocket.onerror = onError;
    websocket.onmessage = onMessage;
}

function onOpen(event) {
    console.log('Verbindung hergestellt');
    setConnectionStatus('connected');
    var modal = document.getElementById('settingsModal');
    if (modal && modal.style.display !== 'none') {
        requestConfig();
    }
}

function onClose(event) {
    console.log('Verbindung getrennt. Versuche Neuverbindung...');
    setConnectionStatus('reconnecting');
    if (!reconnectTimer) {
        reconnectTimer = setTimeout(initWebSocket, 2000);
    }
}

function onError(event) {
    console.error('WebSocket-Fehler');
    setConnectionStatus('reconnecting');
    if (websocket) {
        websocket.close();
    }
}

// Nachricht vom ESP32 empfangen
function onMessage(event) {
    console.log("Daten empfangen:", event.data);
    try {
        var myObj = JSON.parse(event.data);

        if (myObj.action) {
            switch (myObj.action) {

                case "start game":
                    startGameUI(myObj.mode, myObj.durationMs);
                    break;

                case "update counter":
                    updateScores(myObj.scoreP1, myObj.scoreP2);
                    break;

                case "end of game":
                    endGameUI(myObj);
                    break;

                case "config_data":
                    applyConfigToModal(myObj);
                    break;

                default:
                    console.warn("Unbekannte Aktion:", myObj.action);
            }
        }
    } catch (e) {
        console.error("Fehler beim Parsen der JSON:", e);
    }
}

/* =======================================
   UI UPDATE FUNKTIONEN
======================================== */

function updateTimerDisplay() {
    var remainingSec = Math.max(0, Math.ceil((timerEndTimeMs - Date.now()) / 1000));
    document.getElementById("timerValue").textContent = String(remainingSec);
    if (remainingSec <= 0 && timerInterval) {
        clearInterval(timerInterval);
        timerInterval = null;
    }
}

function startGameUI(mode, durationMs) {
    // Ansicht wechseln
    hide(document.getElementById("endofgamescreen"));
    show(document.getElementById("gamescreen"));
    hide(document.getElementById("nameInputSection"));

    // Scores zurücksetzen
    document.getElementById("scoreP1").textContent = "0";
    document.getElementById("scoreP2").textContent = "0";

    // Layout je nach Modus anpassen
    if (mode === "single") {
        document.getElementById("p1Label").textContent = "Score";
        hide(document.getElementById("p2Section"));
    } else {
        document.getElementById("p1Label").textContent = "Player 1";
        show(document.getElementById("p2Section"));
    }

    // Wanduhrbasierten Timer starten (verhindert Drift im Hintergrund-Tab)
    var totalMs = (typeof durationMs === "number" && durationMs > 0) ? durationMs : 60000;
    timerEndTimeMs = Date.now() + totalMs;
    if (timerInterval) {
        clearInterval(timerInterval);
        timerInterval = null;
    }
    updateTimerDisplay();
    timerInterval = setInterval(updateTimerDisplay, 250);
}

function updateScores(p1, p2) {
    if (p1 !== undefined) document.getElementById("scoreP1").textContent = String(p1);
    if (p2 !== undefined) document.getElementById("scoreP2").textContent = String(p2);
}

function endGameUI(myObj) {
    if (timerInterval) {
        clearInterval(timerInterval);
        timerInterval = null;
    }
    
    // Finalen Score vom ESP32 übernehmen, um Asynchronitäten zu vermeiden
    if (myObj.finalScoreP1 !== undefined) document.getElementById("scoreP1").textContent = String(myObj.finalScoreP1);
    if (myObj.finalScoreP2 !== undefined) document.getElementById("scoreP2").textContent = String(myObj.finalScoreP2);

    // Ansicht wechseln
    hide(document.getElementById("gamescreen"));
    show(document.getElementById("endofgamescreen"));

    // Info für "Letztes Spiel" aktualisieren
    updateFinalScoreDisplay(myObj);

    // Highscores rendern
    if (myObj.highscoreList && Array.isArray(myObj.highscoreList)) {
        renderHighscores(myObj.highscoreList, myObj.isDefaultTime);
    }
}

function updateFinalScoreDisplay(myObj) {
    var display = document.getElementById("finalScoreDisplay");
    if (!display) return;

    if (myObj && myObj.hasPlayedGame === false) {
        display.textContent = "Noch kein Spiel gespielt";
        return;
    }

    var p1Score = (myObj && myObj.finalScoreP1 !== undefined)
        ? myObj.finalScoreP1
        : (parseInt(document.getElementById("scoreP1").textContent, 10) || 0);
    var p2Score = (myObj && myObj.finalScoreP2 !== undefined)
        ? myObj.finalScoreP2
        : (parseInt(document.getElementById("scoreP2").textContent, 10) || 0);
    var isMulti = (myObj && myObj.mode)
        ? (myObj.mode === "multi")
        : (document.getElementById("p2Section").style.display !== "none");

    display.textContent = "";
    if (!isMulti) {
        display.textContent = `Singleplayer: ${p1Score} Punkte`;
    } else {
        display.appendChild(document.createTextNode("Multiplayer"));
        display.appendChild(document.createElement("br"));
        display.appendChild(document.createTextNode("-"));
        display.appendChild(document.createElement("br"));
        display.appendChild(document.createTextNode(`P1: ${p1Score} | P2: ${p2Score}`));
        display.appendChild(document.createElement("br"));

        var winnerEl = document.createElement("strong");
        if (p1Score > p2Score) winnerEl.textContent = "(Player 1 gewinnt!)";
        else if (p2Score > p1Score) winnerEl.textContent = "(Player 2 gewinnt!)";
        else winnerEl.textContent = "(Unentschieden!)";
        display.appendChild(winnerEl);
    }
}

function renderHighscores(highscores, isDefaultTime) {
    var listContainer = document.getElementById("highscoreDisplay");
    if (!listContainer) return;

    currentHighscoreIsDefaultTime = (isDefaultTime !== undefined) ? Boolean(isDefaultTime) : true;

    var titleElement = document.querySelector(".highscores h2");
    if (titleElement) {
        titleElement.textContent = currentHighscoreIsDefaultTime
            ? "Highscores (60s)"
            : "Highscores (Custom Zeit)";
    }

    listContainer.textContent = "";
    var pendingEditIndex = -1;

    highscores.forEach(function (player, index) {
        var listItem = document.createElement("div");
        listItem.className = "highscore-item";
        listItem.textContent = `${index + 1} — ${player.playerName}: ${player.counterValue} pts`;

        if (player.playerName === "Insert Name") {
            listItem.style.cursor = "pointer";
            listItem.onclick = function() { showEditForm(index); };
            if (pendingEditIndex === -1) {
                pendingEditIndex = index;
            }
        }

        listContainer.appendChild(listItem);
    });

    if (pendingEditIndex !== -1) {
        showEditForm(pendingEditIndex);
    } else {
        hide(document.getElementById("nameInputSection"));
    }
}

function showEditForm(index) {
    selectedHighscore = index;

    var items = document.getElementsByClassName("highscore-item");
    for (var i = 0; i < items.length; i++) {
        items[i].classList.remove("selected");
    }

    if (items[index]) {
        items[index].classList.add("selected");
    }

    var input = document.getElementById("playerNameInput");
    input.value = "";
    show(document.getElementById("nameInputSection"));
    input.focus();
}

// Namensformular an ESP32 senden
function handlePlayerNameForm(event) {
    event.preventDefault(); // Verhindert das Neuladen der Seite
    var nameInput = document.getElementById("playerNameInput").value.trim();

    if (nameInput && websocket && websocket.readyState === WebSocket.OPEN) {
        const data = {
            action: "set name",
            index: selectedHighscore,
            playerName: nameInput,
            isDefaultTime: currentHighscoreIsDefaultTime
        };
        websocket.send(JSON.stringify(data));
        
        // Feld nach dem Senden verstecken, wir warten auf die neue Liste vom ESP32
        hide(document.getElementById("nameInputSection"));

        var items = document.getElementsByClassName("highscore-item");
        for (var i = 0; i < items.length; i++) {
            items[i].classList.remove("selected");
        }
    }
}

/* =======================================
   SETTINGS MODAL FUNKTIONEN
======================================== */
function requestConfig() {
    if (websocket && websocket.readyState === WebSocket.OPEN) {
        websocket.send(JSON.stringify({ action: "get_config" }));
    }
}

function openSettingsModal() {
    var confirmField = document.getElementById('resetConfirmField');
    var resetBtn = document.getElementById('resetBtn');
    if (confirmField) confirmField.style.display = 'none';
    if (resetBtn) resetBtn.style.display = 'block';

    show(document.getElementById('settingsModal'));
    requestConfig();
}

function closeSettingsModal() {
    hide(document.getElementById('settingsModal'));
}

function handleModalBackdropClick(event) {
    if (event.target && event.target.id === 'settingsModal') {
        closeSettingsModal();
    }
}

function updateBrightnessLabel(percent) {
    var el = document.getElementById('ledBrightnessValue');
    if (el) el.textContent = String(percent);
}

function applyConfigToModal(cfg) {
    if (cfg.gameDurationMs) {
        document.getElementById('gameDurationMs').value = Math.round(cfg.gameDurationMs / 1000);
    }
    if (cfg.autoStartEnabled !== undefined) {
        document.getElementById('autoStartEnabled').checked = Boolean(cfg.autoStartEnabled);
    }
    if (cfg.autoStartIntervalMs) {
        document.getElementById('autoStartIntervalSec').value = Math.round(cfg.autoStartIntervalMs / 1000);
    }
    if (cfg.brightness !== undefined) {
        var percent = Math.max(10, Math.min(100, Math.round((cfg.brightness / 255) * 100)));
        var slider = document.getElementById('ledBrightness');
        if (slider) slider.value = String(percent);
        updateBrightnessLabel(percent);
    }
    if (cfg.idleAnimEnabled !== undefined) {
        document.getElementById('idleAnimEnabled').checked = Boolean(cfg.idleAnimEnabled);
    }
    if (cfg.idleAnimTimeoutMs) {
        document.getElementById('idleAnimTimeoutSec').value = Math.round(cfg.idleAnimTimeoutMs / 1000);
    }
    if (cfg.idleAnimStyle) {
        document.getElementById('idleAnimStyle').value = cfg.idleAnimStyle;
    }
    if (cfg.colorStartAnim) document.getElementById('colorStartAnim').value = cfg.colorStartAnim.toLowerCase();
    if (cfg.colorP1) document.getElementById('colorP1').value = cfg.colorP1.toLowerCase();
    if (cfg.colorP2) document.getElementById('colorP2').value = cfg.colorP2.toLowerCase();
    if (cfg.colorP1Ripple) document.getElementById('colorP1Ripple').value = cfg.colorP1Ripple.toLowerCase();
    if (cfg.colorP2Ripple) document.getElementById('colorP2Ripple').value = cfg.colorP2Ripple.toLowerCase();
}

function saveConfig(event) {
    event.preventDefault();
    var btn = document.getElementById('saveBtn');
    var text = document.getElementById('saveBtnText');

    if (!websocket || websocket.readyState !== WebSocket.OPEN) {
        btn.classList.add('error-state');
        text.innerText = '✗ Keine Verbindung';
        setTimeout(function() {
            btn.classList.remove('error-state');
            text.innerText = 'Speichern';
        }, 2000);
        return;
    }

    var brightnessPct = parseInt(document.getElementById('ledBrightness').value, 10) || 100;
    var brightnessRaw = Math.max(25, Math.min(255, Math.round((brightnessPct / 100) * 255)));

    var config = {
        action: "set_config",
        gameDurationMs: parseInt(document.getElementById('gameDurationMs').value, 10) * 1000,
        autoStartEnabled: document.getElementById('autoStartEnabled').checked,
        autoStartIntervalMs: parseInt(document.getElementById('autoStartIntervalSec').value, 10) * 1000,
        brightness: brightnessRaw,
        idleAnimEnabled: document.getElementById('idleAnimEnabled').checked,
        idleAnimTimeoutMs: parseInt(document.getElementById('idleAnimTimeoutSec').value, 10) * 1000,
        idleAnimStyle: document.getElementById('idleAnimStyle').value,
        colorStartAnim: document.getElementById('colorStartAnim').value,
        colorP1: document.getElementById('colorP1').value,
        colorP2: document.getElementById('colorP2').value,
        colorP1Ripple: document.getElementById('colorP1Ripple').value,
        colorP2Ripple: document.getElementById('colorP2Ripple').value
    };

    websocket.send(JSON.stringify(config));

    btn.classList.add('success-state');
    text.innerText = '✓ Gespeichert!';
    setTimeout(function() {
        btn.classList.remove('success-state');
        text.innerText = 'Speichern';
    }, 1500);
}

function sendRemoteAction(action) {
    if (websocket && websocket.readyState === WebSocket.OPEN) {
        websocket.send(JSON.stringify({ action: action }));
        closeSettingsModal();
    }
}

function showResetConfirm() {
    document.getElementById('resetBtn').style.display = 'none';
    document.getElementById('resetConfirmField').style.display = 'block';
}

function confirmReset(isYes) {
    var resetBtn = document.getElementById('resetBtn');
    var confirmField = document.getElementById('resetConfirmField');
    confirmField.style.display = 'none';
    resetBtn.style.display = 'block';

    if (!isYes) return;

    if (!websocket || websocket.readyState !== WebSocket.OPEN) {
        var orig = resetBtn.innerText;
        resetBtn.innerText = '✗ Keine Verbindung';
        setTimeout(function() { resetBtn.innerText = orig; }, 2000);
        return;
    }

    websocket.send(JSON.stringify({ action: "reset_highscore" }));
    var oldText = resetBtn.innerText;
    resetBtn.innerText = '✓ Gelöscht!';
    resetBtn.classList.add('success-state');
    setTimeout(function() {
        resetBtn.innerText = oldText;
        resetBtn.classList.remove('success-state');
    }, 2000);
}

/* =======================================
   HILFSFUNKTIONEN
======================================== */
function hide(element) {
    if (element) element.style.display = 'none';
}

function show(element) {
    if (element) element.style.display = 'flex';
}