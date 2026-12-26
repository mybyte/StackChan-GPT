# StackChan Simulator

Die Desktop-App startet den ESP32-S3 mit der StackChan-GPT-Firmware für SD-Avatare. Im Standardmodus **Host-Netzwerk** öffnet die Firmware Agent.ai und spielt Benders Animationen von der virtuellen microSD-Karte ab. Die App verwendet das 3D-Modell aus der Flutter-App und zeigt die tatsächlich von der Firmware gezeichneten Pixel. Die Firmware läuft lokal in WebAssembly. Für den Betrieb sind weder WSL noch eine ESP-IDF-Installation erforderlich.

![Bender auf dem virtuellen StackChan nach dem Start mit Host-Netzwerk](docs/bender.png)

## Starten

Ein fertiges Paket vollständig entpacken und die Anwendung **StackChan Simulator** öffnen. Unter Windows gehören die Dateien neben der EXE dazu. Unter Linux braucht die App eine grafische Sitzung und funktionierende Audioausgabe. Unter macOS die passende Architektur wählen. Lokale Entwicklungspakete sind nicht mit einem Entwicklerzertifikat signiert oder notarisiert.

Für den Start aus dem Projekt werden Node.js ab 22.12 und npm benötigt. Vom Projektstamm aus ausführen.

```sh
cd simulator
npm ci
npm start
```

Der erste Start lädt die benötigten Laufzeitdateien von GitHub. Die Prüfsummen für die Emulator- und Hardwaremodule sind in [scripts/prepare.cjs](scripts/prepare.cjs) festgelegt. Weitere Starts verwenden die geprüften lokalen Dateien. Unter Windows bei gesperrten PowerShell-Skripten `npm.cmd` verwenden.

## Netzwerk

Standardmäßig nutzt der virtuelle StackChan die Internetverbindung des Rechners. Die mitgelieferte Firmware verbindet sich beim Start automatisch mit **StackChan-Sim**, auch wenn bereits ein anderes WLAN gespeichert ist. Das funktioniert auch über Ethernet. Die App braucht keine WLAN-Zugangsdaten vom Rechner. Das WLAN-Profil der Firmware wird nur im laufenden Simulator überlagert und beim Speichern wiederhergestellt.

Unten auf **Host-Netzwerk** klicken, den gewünschten Modus wählen und **Übernehmen und neu starten** drücken. Die Auswahl bleibt beim nächsten App-Start erhalten.

- **Internet über den Rechner** erlaubt ausgehende Verbindungen zu öffentlichen IPv4-Adressen. Die Firmware kann damit beispielsweise die OpenAI-API erreichen. Die Anmeldung beim jeweiligen Dienst erfolgt weiterhin in der Firmware.
- **Internet, lokale APIs und LAN** gibt zusätzlich private Adressen frei. Für einen Dienst auf dem eigenen Rechner in der Firmware z. B. `http://host.stackchan.internal:8080` verwenden. Der Simulator leitet diese Adresse an `127.0.0.1:8080` auf dem Rechner weiter. Für andere Geräte die jeweilige LAN-Adresse verwenden. Diesen Modus nur für vertrauenswürdige Firmware aktivieren.
- **Offline** trennt die Firmware vom Netzwerk des Rechners. In der WLAN-Einrichtung der mitgelieferten Firmware öffnet **Skip** den Launcher.

![Netzwerkmenü des Simulators](docs/network.png)

Der grüne Punkt zeigt die Verbindung zum virtuellen WLAN an. Ob ein bestimmter Dienst erreichbar ist, hängt auch von DNS, Firewall, VPN und der Internetverbindung des Rechners ab. Ein reiner HTTP-Proxy des Browsers wird nicht übernommen. Die App verwendet [ESP-EMUs Browser-NAT](https://github.com/espressif/esp-emulator/blob/v1.6.0/docs/guides/BROWSER.md#browser-nat-api) und öffnet ausgehende TCP- und UDP-Verbindungen im Electron-Hauptprozess. Der Rechner löst DNS-Namen auf und liefert die Uhrzeit für SNTP. TLS und Zertifikatsprüfung bleiben bei der Firmware. IPv6 und echte WLAN-Funkbedingungen werden nicht simuliert.

Die automatische WLAN-Auswahl setzt das StackChan-Format der NVS-Partition voraus. Bei eigenen Firmware-Abbildern mit anderem Speicherlayout das offene WLAN **StackChan-Sim** in der Firmware wählen, sofern sie eine WLAN-Auswahl anbietet.

### Konfigurationsportal

Bei laufender Emulation unten **Host-Netzwerk** oder **Host + LAN** anklicken und **Konfigurationsportal öffnen** wählen. Der Simulator verbindet sich im virtuellen WLAN über HTTPS mit der Firmware und prüft das Zertifikat des aktiven Boards. Der erste Verbindungsaufbau kann einige Sekunden dauern.

Öffne für die erste Anmeldung auf dem virtuellen StackChan **SETUP → Agent.ai**. Lass diese Ansicht geöffnet, gib den achtstelligen Code im Portalfenster ein und lege ein Administratorpasswort fest. Bei späteren Anmeldungen genügt das Passwort. Im Portal lassen sich Modell, Basis-URL, Stimme und weitere Agent.ai-Einstellungen ändern. Beim Neustart bleibt die Konfiguration im virtuellen Flash erhalten.

Die auf dem Display angezeigte IP gilt nur im virtuellen WLAN. Falls das Portal nicht erreichbar ist, prüfe, ob die Emulation läuft, öffne auf dem StackChan **SETUP → Agent.ai** und wähle im Portalfenster **Erneut versuchen**.

## Bedienung

- Links klicken, gedrückt halten oder ziehen simuliert den Touchscreen. Die drei Tasten links und die Oberseite des Modells betätigen die Kopfsensoren. Rechts ziehen dreht das Modell. Mausrad und Plus/Minus zoomen. **0** setzt die Ansicht zurück.
- **Display** öffnet die flache, vergrößerte Touchansicht. Sie ist auch verfügbar, wenn WebGL fehlt.
- **Pause** hält die Emulation an. Der orange Einschaltknopf speichert den Zustand und schaltet das Board aus. **Neustart** lädt die Firmware mit dem gespeicherten Zustand.
- Über **Bender · SD** lässt sich ein eigenes zusammengeführtes, unverschlüsseltes ESP32-S3-Abbild öffnen. Erwartet werden der Bootloader bei Offset 0 und die Partitionstabelle bei 0x8000. Eine einzelne Anwendungsdatei reicht nicht. Beim nächsten App-Start ist wieder die mitgelieferte Firmware ausgewählt.

![Launcher nach dem Überspringen der WLAN-Einrichtung im Offline-Modus](docs/launcher.png)

## Audio und Kamera

Unter **Einstellungen** das Mikrofon, den Audioausgang und die Webcam auswählen. Der Pegel zeigt das Eingangssignal, **Testton** prüft den ausgewählten Ausgang. Bei aktiver Webcam erscheint eine Live-Vorschau. Die Liste kann nach der ersten Gerätefreigabe weitere Einträge enthalten. Änderungen sind sofort in der Vorschau aktiv. **Abbrechen** stellt die bisherige Auswahl wieder her. **Speichern** übernimmt sie für den nächsten Start.

![Geräteeinstellungen](docs/settings.png)

Mikrofon und Kamera sind anfangs ausgeschaltet. Erst nach Aktivierung öffnet die App die ausgewählten Geräte. Die Tasten rechts ändern die gespeicherte Freigabe direkt. Beim Ausschalten des Boards werden beide Geräte freigegeben. Pause hält die Emulation an, während die Medienvorschau verfügbar bleibt.

Die Audioanbindung übergibt Mono-PCM an die virtuellen I²S-Bausteine. Die Webcam liefert auf Anfrage 320 × 240 Pixel in UYVY über den virtuellen DVP-Kameraeingang. Bei deaktivierter Webcam erhält die Firmware Schwarzbilder. Das Mikrofonarray, die Raumakustik und die Mechanik der Servos sind vereinfacht.

## Speicher und Grenzen

- Für die eingebaute Firmware (`defaults/stackchan-avatar.bin`) legt der Simulator auf jeder neuen Karte `/avatars/active.txt` mit dem Namen `bender` und `/avatars/bender.sca` mit 36 Animationen aus `defaults/bender.sca` an. Gespeicherte Karten bleiben erhalten. Eigene Firmware-Abbilder starten mit einer leeren Karte.
- Virtueller Flash und die 64-MB-FAT32-Karte werden je Firmware-Abbild separat im lokalen Electron-Profil gespeichert. Die Speicherung erfolgt beim Ausschalten, beim Neustart, beim Firmwarewechsel und beim regulären Schließen. Nach erzwungenem Beenden kann der letzte Stand fehlen.
- Beim ersten Start mit Host-Netzwerk übernimmt der Simulator eine Kopie des bisherigen Offline-Speicherstands, sofern vorhanden. Danach bleiben beide Speicherstände getrennt. Die beiden Online-Modi teilen sich Flash und SD-Karte.
- **Speicher zurücksetzen** löscht nach Bestätigung Flash und Karte nur für das aktive Profil des gewählten Abbilds. Die Originaldatei und das jeweils andere Profil bleiben unverändert.
- **Nur Testdaten verwenden.** Flash und Karte bleiben im lokalen Electron-Profil gespeichert.
- Die Kopplung mit einem realen Bluetooth-Gerät ist nicht eingerichtet.

## Testen und paketieren

```sh
npm test
npm run smoke
npm run package
```

`npm test` prüft unter anderem die WLAN-Überlagerung, DNS, die Zeitsynchronisation, lokale HTTP- und UDP-Verbindungen, Speicherformat, LCD-Daten und Medien. `npm run smoke` startet die Firmware in einem unsichtbaren Electron-Fenster mit eigenem Testprofil, synthetischer Kamera und synthetischem Mikrofon. Der Test prüft die automatische Verbindung, den Zeitabgleich, die Wiederverbindung mit gespeichertem Profil und den Offline-Modus. Er bedient die Oberfläche und prüft die Medienauswahl und den gespeicherten Zustand. Aufnahmen liegen danach lokal in `test-output/`. Erforderlich sind funktionierende DNS-Auflösung, eine grafische Sitzung mit WebGL und ein Audioausgang.

`npm run package` erzeugt einen Anwendungsordner in `dist/`. Standardmäßig wird für das aktuelle Betriebssystem und die aktuelle Prozessorarchitektur gebaut. Für andere Architekturen sind z. B. `npm run package -- darwin arm64` und `npm run package -- darwin x64` möglich. macOS-Pakete auf einem Dateisystem mit Unterstützung für symbolische Links erstellen. Für eine Veröffentlichung sind Signierung und Notarisierung separat vorzusehen.

### Timer im Emulator testen

Der Timertest läuft mit einer eigenen Firmware und einer frischen virtuellen SD-Karte. Er bedient den Kopfsensor, speist synthetischen Ton ins Mikrofon ein und prüft am virtuellen Verstärker, welche Antworten tatsächlich abgespielt wurden. Lokale HTTPS-Dienste übernehmen Transkription, Chat und Sprachausgabe. Der Test benötigt keinen Zugang zu einem KI-Dienst.

Für den Test ein kurzlebiges TLS-Zertifikat für `main-fixture.invalid` und `wake-fixture.invalid` verwenden. `server.crt` und `server.key` gehören in ein temporäres Verzeichnis außerhalb des Projekts. Für den separaten Simulator-Build in einer eigenen SDK-Konfiguration `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE=y` setzen und mit `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH` auf das öffentliche CA-Zertifikat verweisen. Dieses Testabbild ausschließlich im Emulator verwenden.

Im Projektverzeichnis unter PowerShell mit den passenden Pfaden ausführen.

```powershell
.\stackchan.cmd build-app --target bender-timer-sim --docker --sim-image --sdkconfig C:/testfixture/simconfig
.\stackchan.cmd sim smoke --prepared --activation --timers --activation-tls-fixture C:/testfixture --firmware Pfad/zum/simulator.bin --sd-pack firmware/avatars/bender.sca
```

Der Test schaltet das virtuelle Gerät mit laufenden Timern aus und prüft die verschlüsselte Datei auf der SD-Karte. Nach dem Neustart erwartet er eine gemeinsame Ansage der verpassten Timer. Weitere Prüfungen betreffen den Start aus dem Ruhezustand, einen vorübergehenden HTTP-Fehler, Unterbrechungen beim Sprechen und Zuhören sowie zwei kurz aufeinanderfolgende Ansagen. Das Ergebnis steht in `test-output/run-…/result.json`.

## Komponenten

- [ESP-EMU 1.6.0](https://github.com/espressif/esp-emulator/releases/tag/v1.6.0) liefert den Chip-Emulator, die I²S-Module und die Schnittstellen für virtuelle Geräte.
- [Tiny Robotics v0.9.0](https://github.com/dromerosm/tiny-robotics-bots/releases/tag/v0.9.0) liefert die Modelle für CoreS3, ILI9342 und den StackChan-Körper.
- Electron stellt Desktopfenster und Geräteauswahl bereit. Three.js rendert das vorhandene [GLB-Modell](../app/assets/stack_chan_model.glb). Oberfläche mit Lucide, Inter und JetBrains Mono.
- Lizenztexte für die übernommenen Bestandteile liegen im Paket unter `assets/licenses/` und `emu/vendor/`. Die [Hinweise zur Firmware](../NOTICE) gelten weiterhin.
