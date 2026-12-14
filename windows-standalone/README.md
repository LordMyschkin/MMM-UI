# MMM-UI Standalone für Windows

Die einzelne Datei `MMM-UI.exe` startet direkt unter Windows 10 und 11 (x64).
Sie verwendet Win32, Direct2D, DirectWrite, Winsock und Windows Media
Foundation. Programmsymbol, Farbpalette und Seitenaufbau stammen aus der
macOS-Version von MMM-UI.

## Musikquellen

- **Lokale Dateien** im Menü oben rechts wählen und in den Einstellungen einen
  Musikordner auswählen. MMM-UI liest unterstützte Audiodateien in den
  Unterordnern ein. Die lokale Warteschlange bleibt beim Quellenwechsel
  und beim Beenden erhalten. Die verfügbaren Codecs hängen von Windows ab.
- **MPD-Client** steuert die Wiedergabe am MPD-Server. Voreingestellt ist
  `127.0.0.1:6600`. Host, Port und Passwort lassen sich in den
  Einstellungen ändern. Das Quellenmenü und der Dialog zeigen bis zu fünf
  zuletzt verwendete Server. Das Passwort gilt pro Server für die Sitzung.
- Die **Notentaste** gibt den MPD-Stream über diesen PC wieder, sofern der
  Server einen unterstützten Stream anbietet. Die Stream-URL wird pro
  Server gespeichert. Ohne URL probiert die App beim Einschalten der
  Notentaste Port 8000 und OwnTone auf Port 3689.

## Bedienung

Die Suche bietet **Danach**, **Hinzufügen** und **Play**. **Danach** fügt einen
Titel hinter dem gerade ausgewählten Titel ein. In den Einstellungen lässt
sich je Quelle eine Zielgröße von 1 bis 500 Titeln für das automatische
Auffüllen festlegen. Bei leerer Warteschlange beginnt die Wiedergabe
automatisch. Beim manuellen Auffüllen auf 200 startet sie erst auf Wunsch.

- **Leertaste:** Wiedergabe oder Pause
- **Strg+F:** Suche
- **F2:** Einstellungen
- **F5:** Ansicht aktualisieren
- **Pfeiltasten, Eingabe, Entf:** Warteschlange bedienen
- **Fenstermenü:** In den Infobereich minimieren

## Build

MinGW-w64 mit C++20 verwenden, zum Beispiel die MINGW64-Shell von MSYS2:

```sh
pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-binutils
bash build.sh
```

Der Windows-Build liegt unter `build/MMM-UI.exe`. Compiler und Ressourcen-Tool
lassen sich über `CXX` und `WINDRES` wählen. Der Build funktioniert auch mit
einer Linux-Toolchain für `x86_64-w64-mingw32`.

## Ordner zur Warteschlange hinzufügen

Im MPD-Modus öffnet ein Rechtsklick auf einen Ordner ein Menü mit **Sofort spielen**,
**Als Nächstes einreihen** und **Am Ende einreihen**. Die Titelauswahl umfasst auch Unterordner.
Über **Ausgänge** unten rechts lassen sich MPD- und OwnTone-Ausgänge schalten und, soweit vom Server unterstützt, einzeln regeln.

Im lokalen Modus fügt **Hinzufügen** in einer Ordnerzeile alle Titel des
Ordners einschließlich seiner Unterordner an. **Diesen Ordner hinzufügen**
macht dasselbe für den gerade geöffneten Ordner. Lokale Ordner werden direkt
angezeigt und beim Hinzufügen im Hintergrund eingelesen. Für Metadatensuche
und Zufallsbefüllung verwendet die App weiterhin ihren Hintergrundindex.
