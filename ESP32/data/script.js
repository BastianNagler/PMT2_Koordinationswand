/* WEB SOCKET */
var gateway = `ws://${window.location.hostname}/ws`;
var websocket;
var reconnectTimer = null;

var timerInterval;
var timeLeft = 60;

var selectedHighscore;

window.addEventListener('load', onload);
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

function initWebSocket() {
    if (reconnectTimer) {
        clearTimeout(reconnectTimer);
        reconnectTimer = null;
    }
    console.log('Verbinde mit WebSocket...');
    websocket = new WebSocket(gateway);
    websocket.onopen = onOpen;
    websocket.onclose = onClose;
    websocket.onerror = onError;
    websocket.onmessage = onMessage;
}

function onOpen(event) {
    console.log('Verbindung hergestellt');
    var modal = document.getElementById('settingsModal');
    if (modal && modal.style.display !== 'none') {
        requestConfig();
    }
}

function onClose(event) {
    console.log('Verbindung getrennt. Versuche Neuverbindung...');
    if (!reconnectTimer) {
        reconnectTimer = setTimeout(initWebSocket, 2000);
    }
}

function onError(event) {
    console.error('WebSocket-Fehler');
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

function startGameUI(mode, durationMs) {
    // Ansicht wechseln
    hide(document.getElementById("endofgamescreen"));
    show(document.getElementById("gamescreen"));
    hide(document.getElementById("nameInputSection"));

    // Scores zurücksetzen
    document.getElementById("scoreP1").innerHTML = "0";
    document.getElementById("scoreP2").innerHTML = "0";

    // Layout je nach Modus anpassen
    if (mode === "single") {
        document.getElementById("p1Label").innerHTML = "Score";
        hide(document.getElementById("p2Section"));
    } else {
        document.getElementById("p1Label").innerHTML = "Player 1";
        show(document.getElementById("p2Section"));
    }

    // Timer im Browser starten
    timeLeft = durationMs ? Math.round(durationMs / 1000) : 60;
    document.getElementById("timerValue").innerHTML = timeLeft;
    clearInterval(timerInterval); // Alten Timer sicherheitshalber löschen
    
    timerInterval = setInterval(function() {
        timeLeft--;
        if (timeLeft >= 0) {
            document.getElementById("timerValue").innerHTML = timeLeft;
        } else {
            clearInterval(timerInterval); // Stoppen, wenn 0 erreicht
        }
    }, 1000);
}

function updateScores(p1, p2) {
    if (p1 !== undefined) document.getElementById("scoreP1").innerHTML = p1;
    if (p2 !== undefined) document.getElementById("scoreP2").innerHTML = p2;
}

function endGameUI(myObj) {
    clearInterval(timerInterval); // Timer stoppen, falls er noch lief
    
    // Finalen Score vom ESP32 übernehmen, um Asynchronitäten zu vermeiden
    if (myObj.finalScoreP1 !== undefined) document.getElementById("scoreP1").innerHTML = myObj.finalScoreP1;
    if (myObj.finalScoreP2 !== undefined) document.getElementById("scoreP2").innerHTML = myObj.finalScoreP2;

    // Ansicht wechseln
    hide(document.getElementById("gamescreen"));
    show(document.getElementById("endofgamescreen"));

    // Info für "Letztes Spiel" aktualisieren
    updateFinalScoreDisplay();

    // Highscores rendern
    if (myObj.highscoreList && Array.isArray(myObj.highscoreList)) {
        renderHighscores(myObj.highscoreList, myObj.isDefaultTime);
    }
}

function updateFinalScoreDisplay() {
    var p1Score = parseInt(document.getElementById("scoreP1").innerText) || 0;
    var p2Score = parseInt(document.getElementById("scoreP2").innerText) || 0;
    var p2Visible = document.getElementById("p2Section").style.display !== "none";
    
    var text = "";
    if (!p2Visible) {
        text = `Singleplayer: ${p1Score} Punkte`;
    } else {
        text = `Multiplayer<br>
                - <br>
                P1: ${p1Score} | P2: ${p2Score}<br>`;
        if (p1Score > p2Score) text += "<strong>(Player 1 gewinnt!)</strong>";
        else if (p2Score > p1Score) text += "<strong>(Player 2 gewinnt!)</strong>";
        else text += "<strong>(Unentschieden!)</strong>";
    }
    
    document.getElementById("finalScoreDisplay").innerHTML = text;
}

function renderHighscores(highscores, isDefaultTime) {
    var listContainer = document.getElementById("highscoreDisplay");
    if (!listContainer) return;

    var titleElement = document.querySelector(".highscores h2");
    if (titleElement) {
        if (isDefaultTime || isDefaultTime === undefined) {
            titleElement.innerText = "Highscores (60s)";
        } else {
            titleElement.innerText = "Highscores (Custom Zeit)";
        }
    }

    listContainer.innerHTML = "";

    highscores.forEach(function (player, index) {
        var listItem = document.createElement("div");
        listItem.className = "highscore-item";
        listItem.onclick = function(){showEditForm(index, player.playerName);};
        
        listItem.innerHTML = `${index + 1} — ${player.playerName}: ${player.counterValue} pts`;
        
        listContainer.appendChild(listItem);

        if(player.playerName == "Insert Name"){
            showEditForm(index, player.playerName);
        }
    });

}

function showEditForm(index, oldName){
    selectedHighscore = index;

    var items = document.getElementsByClassName("highscore-item");
    for (var i = 0; i < items.length; i++) {
        items[i].classList.remove("selected");
    }
    
    if (items[index]) {
        items[index].classList.add("selected");
    }

    document.getElementById("playerNameInput").value = oldName;
    show(document.getElementById("nameInputSection"));
    document.getElementById("playerNameInput").innerHtml = oldName;
    document.getElementById("playerNameInput").focus();
}

// Namensformular an ESP32 senden
function handlePlayerNameForm(event) {
    event.preventDefault(); // Verhindert das Neuladen der Seite
    var nameInput = document.getElementById("playerNameInput").value;

    if (nameInput && websocket && websocket.readyState === WebSocket.OPEN) {
        const data = {
            action: "set name",
            index: selectedHighscore,
            playerName: nameInput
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

    var config = {
        action: "set_config",
        gameDurationMs: parseInt(document.getElementById('gameDurationMs').value, 10) * 1000,
        autoStartEnabled: document.getElementById('autoStartEnabled').checked,
        autoStartIntervalMs: parseInt(document.getElementById('autoStartIntervalSec').value, 10) * 1000,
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