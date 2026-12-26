# Stream Tuner für OBS

**Dein Stream sieht immer so gut aus, wie es deine Internetverbindung gerade erlaubt.** Wird dein Upload mitten im Stream schlechter, sehen deine Zuschauer ein etwas weicheres Bild statt Ruckeln. Hat dein PC zwei Grafikkarten, kannst du außerdem auswählen, auf welcher OBS läuft.

### [⬇ Herunterladen für Windows](https://github.com/rennerdo30/obs-stream-tuner/releases/latest/download/obs-gpu-select-setup.exe)

![Das Fenster von Stream Tuner in OBS](docs/images/dialog-de.png)

## Installieren

1. Schließe OBS.
2. [Lade das Setup herunter](https://github.com/rennerdo30/obs-stream-tuner/releases/latest/download/obs-gpu-select-setup.exe) und öffne es.
   - Zeigt Windows ein blaues Fenster „Der Computer wurde durch Windows geschützt“? Klicke auf **Weitere Informationen** und dann auf **Trotzdem ausführen**. Das kommt, weil das Setup keine gekaufte Signatur hat.
   - Fragt Windows, ob die App Änderungen vornehmen darf? Klicke auf **Ja**.
3. Öffne OBS. Hat dein PC zwei Grafikkarten, wähle eine aus und klicke auf **Speichern und OBS neu starten**.

Fertig! Ab dem nächsten Stream läuft alles von selbst. Die Einstellungen findest du in OBS unter **Werkzeuge > Stream Tuner**.

## Was passiert beim Streamen?

- **Dein Upload wird schlechter:** Die Bitrate geht sofort runter, bevor OBS viele Bilder wegwerfen muss.
- **Dein Upload erholt sich:** Sie geht Schritt für Schritt wieder hoch, bis zum Limit deiner Plattform (bei Twitch 6000 kbit/s).

Im Fenster von Stream Tuner siehst du live, wie gut deine Verbindung gerade ist. Kann ein Stream nicht angepasst werden, steht dort auch, warum.

## Gut zu wissen

- **Updates** kommen von selbst: Gibt es eine neue Version, fragt dich OBS beim Start. Ein Klick genügt. Während du streamst oder aufnimmst, wirst du nicht gefragt.
- **Aufnahmen:** Benutzt deine Aufnahme den Encoder des Streams, ändert sich ihre Qualität mit. Stell in OBS für Aufnahmen einen eigenen Encoder ein, wenn du das nicht möchtest.
- **Spielaufnahme bei zwei Grafikkarten:** Benutze einfach die normale *Spielaufnahme*. Das Plugin schickt das Bild auf dem schnellen Weg von Karte zu Karte. Ist dort der *SLI-/Crossfire-Aufnahmemodus (Langsam)* eingeschaltet, fragt dich das Plugin, ob es ihn ausschalten soll. Klicke dann auf **Ausschalten**.
- **Ruckelt dein Spiel, seit OBS auf der anderen Karte läuft?** Das Kopieren kostet etwas Leistung. Probiere dann die andere Karte aus.
- **OBS startet nicht mehr?** Das kann passieren, wenn eine Grafikkarte ausgebaut wurde. Öffne im Startmenü **OBS-Grafikkarte zurücksetzen**.
- **Encoder:** Welche Karte den Stream kodiert, stellst du weiterhin in OBS unter *Einstellungen > Ausgabe* ein, bei einer NVIDIA-Karte zum Beispiel *NVIDIA NVENC*.
