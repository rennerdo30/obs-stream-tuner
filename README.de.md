# Grafikkarte für OBS auswählen

**Such dir aus, auf welcher Grafikkarte OBS läuft.** Für Streaming-PCs mit zwei Grafikkarten, zum Beispiel einer für Spiele und einer für den Stream.

### [⬇ Herunterladen für Windows](https://github.com/rennerdo30/obs-gpu-select/releases/latest/download/obs-gpu-select-setup.exe)

![Das Fenster zum Auswählen der Grafikkarte](docs/images/dialog-de.png)

## Installieren

1. Schließe OBS.
2. [Lade das Setup herunter](https://github.com/rennerdo30/obs-gpu-select/releases/latest/download/obs-gpu-select-setup.exe) und öffne es.
   - Zeigt Windows ein blaues Fenster „Der Computer wurde durch Windows geschützt“? Klicke auf **Weitere Informationen** und dann auf **Trotzdem ausführen**. Das kommt, weil das Setup keine gekaufte Signatur hat.
   - Fragt Windows, ob die App Änderungen vornehmen darf? Klicke auf **Ja**.
3. Öffne OBS, wähle deine Grafikkarte und klicke auf **Speichern und OBS neu starten**.

Fertig! Später ändern kannst du sie in OBS unter **Werkzeuge > Grafikkarte auswählen**.

## Gut zu wissen

- **Updates** kommen von selbst: Gibt es eine neue Version, fragt dich OBS beim Start. Ein Klick genügt. Während du streamst oder aufnimmst, wirst du nicht gefragt.
- **Spielaufnahme:** Benutze einfach die normale *Spielaufnahme*. Das Plugin schickt das Bild auf dem schnellen Weg von Karte zu Karte. Ist dort der *SLI-/Crossfire-Aufnahmemodus (Langsam)* eingeschaltet, fragt dich das Plugin, ob es ihn ausschalten soll. Klicke dann auf **Ausschalten**.
- **Ruckelt dein Spiel seitdem?** Das Kopieren kostet trotzdem etwas Leistung. Probiere dann die andere Karte aus.
- **OBS startet nicht mehr?** Das kann passieren, wenn eine Grafikkarte ausgebaut wurde. Öffne im Startmenü **OBS-Grafikkarte zurücksetzen**.
- **Encoder:** Welche Karte den Stream kodiert, stellst du weiterhin in OBS unter *Einstellungen > Ausgabe* ein, bei einer NVIDIA-Karte zum Beispiel *NVIDIA NVENC*.
