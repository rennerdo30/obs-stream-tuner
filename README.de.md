# Stream Tuner für OBS

**Dein Stream sieht immer so gut aus, wie es deine Internetverbindung gerade erlaubt.** Wird dein Upload mitten im Stream schlechter, sehen deine Zuschauer ein etwas weicheres Bild statt Ruckeln. Außerdem bleiben deine Stimme, das Spiel und die Musik immer gleich laut, und bei zwei Grafikkarten kannst du auswählen, auf welcher OBS läuft.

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

- **Ein Spiel braucht die Grafikkarte:** Der Encoder nimmt schnellere Einstellungen, bevor der Stream ruckelt. Ist wieder Platz, nimmt er schönere. Encoder, Auflösung und Bildrate bleiben immer gleich.

Im Fenster von Stream Tuner siehst du live, wie gut deine Verbindung gerade ist. Kann ein Stream nicht angepasst werden, steht dort auch, warum.

### Mach zuerst einen Teststream

Mit NVIDIA-Karten hat das Anpassen der Encoder-Einstellungen noch niemand ausprobiert. Mach deshalb vor dem ersten echten Stream einen Test, den niemand sieht:

1. Setze in OBS unter **Einstellungen > Stream** bei Twitch den Haken bei **Bandbreitentestmodus aktivieren**.
2. Starte den Stream und ein Spiel und lass beides etwa 10 Minuten laufen.
3. Beende den Stream und **nimm den Haken wieder raus**.

Gibt es dabei ein Problem, schalte im Fenster von Stream Tuner **Encoder-Einstellungen an die Grafikkarte anpassen** aus.

## Immer die gleiche Lautstärke

Ein Spiel ist doppelt so laut wie das nächste? So bleibt die Balance immer gleich:

![Der Ton-Tab von Stream Tuner](docs/images/sound-de.png)

1. Öffne in OBS **Werkzeuge > Stream Tuner** und dort den Tab **Ton**.
2. Setze den Haken bei **Ton automatisch ausbalancieren**.
3. Sag dem Plugin, was dein Mikrofon, dein Spiel und deine Musik ist. Klicke auf **Speichern**.

Bei einem neuen Spiel stimmt die Lautstärke nach wenigen Sekunden. Mit den drei Reglern stellst du ein, wie laut Stimme, Spiel und Musik grundsätzlich sein sollen. Wenn du sprichst, wird nichts von selbst leiser.

**Wichtig:** *Desktop-Audio* enthält alles, was du hörst, also Spiel und Musik zusammen. Um beides einzeln auszubalancieren, füge in OBS für das Spiel und für die Musik je eine *Anwendungsaudioaufnahme* hinzu und schalte *Desktop-Audio* stumm.

## Gut zu wissen

- **Updates** kommen von selbst: Gibt es eine neue Version, fragt dich OBS beim Start. Ein Klick genügt. Während du streamst oder aufnimmst, wirst du nicht gefragt.
- **Aufnahmen:** Benutzt deine Aufnahme den Encoder des Streams, ändert sich ihre Qualität mit. Stell in OBS für Aufnahmen einen eigenen Encoder ein, wenn du das nicht möchtest.
- **Spielaufnahme bei zwei Grafikkarten:** Benutze einfach die normale *Spielaufnahme*. Das Plugin schickt das Bild auf dem schnellen Weg von Karte zu Karte. Ist dort der *SLI-/Crossfire-Aufnahmemodus (Langsam)* eingeschaltet, fragt dich das Plugin, ob es ihn ausschalten soll. Klicke dann auf **Ausschalten**.
- **Ruckelt dein Spiel, seit OBS auf der anderen Karte läuft?** Das Kopieren kostet etwas Leistung. Probiere dann die andere Karte aus.
- **OBS startet nicht mehr?** Das kann passieren, wenn eine Grafikkarte ausgebaut wurde. Öffne im Startmenü **OBS-Grafikkarte zurücksetzen**.
- **Encoder:** Welche Karte den Stream kodiert, stellst du weiterhin in OBS unter *Einstellungen > Ausgabe* ein, bei einer NVIDIA-Karte zum Beispiel *NVIDIA NVENC*.
