var gateway = `ws://${window.location.hostname}/ws`;
var websocket;
var reconnectTimer = null;

window.addEventListener('load', onload);

function onload(event) {
    initWebSocket();
}

function initWebSocket() {
    if (reconnectTimer) {
        clearTimeout(reconnectTimer);
        reconnectTimer = null;
    }
    websocket = new WebSocket(gateway);
    websocket.onopen = onOpen;
    websocket.onclose = onClose;
    websocket.onerror = onError;
    websocket.onmessage = onMessage;
}

function onOpen(event) {
    websocket.send(JSON.stringify({ action: "get_config" }));
}

function onClose(event) {
    console.warn('WebSocket getrennt. Versuche Neuverbindung...');
    if (!reconnectTimer) {
        reconnectTimer = setTimeout(initWebSocket, 2000);
    }
}

function onError(event) {
    console.error('WebSocket-Fehler:', event);
    if (websocket) {
        websocket.close();
    }
}

function onMessage(event) {
    try {
        var myObj = JSON.parse(event.data);
        if (myObj.action === "config_data") {
            if (myObj.gameDurationMs) {
                document.getElementById('gameDurationMs').value = Math.round(myObj.gameDurationMs / 1000);
            }
            if (myObj.autoStartEnabled !== undefined) {
                document.getElementById('autoStartEnabled').checked = Boolean(myObj.autoStartEnabled);
            }
            if (myObj.autoStartIntervalMs) {
                document.getElementById('autoStartIntervalSec').value = Math.round(myObj.autoStartIntervalMs / 1000);
            }
            if (myObj.colorStartAnim) document.getElementById('colorStartAnim').value = myObj.colorStartAnim.toLowerCase();
            if (myObj.colorP1) document.getElementById('colorP1').value = myObj.colorP1.toLowerCase();
            if (myObj.colorP2) document.getElementById('colorP2').value = myObj.colorP2.toLowerCase();
            if (myObj.colorP1Ripple) document.getElementById('colorP1Ripple').value = myObj.colorP1Ripple.toLowerCase();
            if (myObj.colorP2Ripple) document.getElementById('colorP2Ripple').value = myObj.colorP2Ripple.toLowerCase();
        }
    } catch (e) {
        console.error('Ungültige JSON-Antwort:', e);
    }
}

function saveConfig(event) {
    event.preventDefault();

    var btn = document.getElementById('saveBtn');
    var text = document.getElementById('saveBtnText');

    if (!websocket || websocket.readyState !== WebSocket.OPEN) {
        btn.style.backgroundColor = '#ff4757';
        text.innerText = '✗ Keine Verbindung';
        setTimeout(function () {
            btn.style.backgroundColor = '';
            text.innerText = 'Speichern';
        }, 2000);
        if (!reconnectTimer) {
            initWebSocket();
        }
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

    btn.classList.add('success');
    text.innerText = '✓ Gespeichert!';

    setTimeout(function () {
        btn.classList.remove('success');
        text.innerText = 'Speichern';
    }, 2000);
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

    if (!isYes) {
        return;
    }

    if (!websocket || websocket.readyState !== WebSocket.OPEN) {
        var prevText = resetBtn.innerText;
        resetBtn.innerText = "✗ Keine Verbindung";
        setTimeout(function () {
            resetBtn.innerText = prevText;
        }, 2000);
        if (!reconnectTimer) {
            initWebSocket();
        }
        return;
    }

    websocket.send(JSON.stringify({ action: "reset_highscore" }));

    var oldText = resetBtn.innerText;
    resetBtn.innerText = "✓ Gelöscht!";
    resetBtn.style.backgroundColor = "#2ed573";
    resetBtn.style.color = "white";
    resetBtn.style.borderColor = "#2ed573";

    setTimeout(function () {
        resetBtn.innerText = oldText;
        resetBtn.style.backgroundColor = "";
        resetBtn.style.color = "";
        resetBtn.style.borderColor = "";
    }, 2000);
}
