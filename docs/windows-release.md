# Windows-Veröffentlichung (issue #33)

Der CI-Job `windows` in `.github/workflows/ci.yml` baut pro Lauf zwei **unsignierte** Dateien und
legt sie als Artifact `windows-release-assets` ab:

| Datei | Zweck |
| --- | --- |
| `aion-windows-x86_64.zip` | portable Version (Ordner → `aion.exe`) |
| `Aion-Setup-windows-x86_64.exe` | Inno-Setup-Installer (`packaging/windows/Aion.iss`) |

Die Signierpflicht gilt weiterhin: **Jedes Release-Asset bekommt eine GPG-`.sig`.** Gebaut und
signiert wird die Veröffentlichung auf omarchy durch den Aion Release Engineer — der Signing-Key
liegt nicht auf PGX, der CI-Job signiert nichts.

## Ablauf pro Release-Tag

1. **Windows-Build zum Tag anstoßen** (der Tag muss gepusht sein):
   `gh workflow run ci.yml -R maajix/Aion --ref v<version>` — alternativ im Reiter *Actions*
   den Workflow *CI* mit „Run workflow“ auf dem Tag ausführen.
2. **Prüfen, dass der Lauf den richtigen Commit gebaut hat:** Die Run-Nummer ermitteln
   (`gh run list -R maajix/Aion --workflow ci.yml --branch v<version>`), der Head-SHA des Runs
   muss auf den Tag zeigen (`git rev-parse v<version>`).
3. **Artefakt holen und signieren** (dieselbe Release-Key wie bei den Linux-Paketen):
   ```sh
   gh run download <run-id> -R maajix/Aion --name windows-release-assets
   gpg --local-user <release-key> --detach-sign aion-windows-x86_64.zip
   gpg --local-user <release-key> --detach-sign Aion-Setup-windows-x86_64.exe
   ```
4. **Alle vier Dateien an den Release hängen:**
   ```sh
   gh release upload v<version> aion-windows-x86_64.zip aion-windows-x86_64.zip.sig \
       Aion-Setup-windows-x86_64.exe Aion-Setup-windows-x86_64.exe.sig -R maajix/Aion
   ```

Die Dateinamen sind festgelegt: Der Updater (`ReleaseUpdates::signedPackageUrl`) sucht exakt diese
Namen und bietet Windows-Nutzern nur Assets an, zu denen eine `.sig` existiert. Namen ändern heißt,
den Kandidaten in `src/releaseupdates.cpp` mitändern.

## Hinweise für den Release-Text (v1, unsigniert)

- Die Executables sind nicht Authenticode-signiert; Windows zeigt beim ersten Start die
  SmartScreen-Warnung „Unbekannter Herausgeber“. Im Release-Hinweis erklären: Download nur von der
  GitHub-Releases-Seite, Signatur mit `gpg --verify <datei>.sig <datei>` prüfbar, Warnung über
  *„Weitere Informationen“ → „Trotzdem ausführen"* bestätigen.
- Ein Zertifikat gegen SmartScreen ist eine separate Owner-Entscheidung (issue #33).

## Was der Updater auf Windows tut

Er wählt das Setup, sonst die ZIP (jeweils nur mit `.sig`), lädt sie herunter und öffnet sie —
das Setup erscheint mit seiner UAC-Abfrage, Aion beendet sich dabei. Ein stiller Selbstumbau der
App findet nicht statt; die neue Version startet der Nutzer selbst. Ohne Windows-Assets im Release
bleibt das alte Verhalten: Der Updater meldet das Update und verlinkt auf die Release-Seite.

## Spätere Härtungsvariante (nicht in v1, issue #67)

Stand in v1 (Umfang aus issue #33): Der Windows-Zweig des Updaters prüft die GPG-Signatur nicht
selbst in der App. Das Gate ist zweifach: Download-Kandidaten sind ausschließlich Assets, zu denen
im Release eine `.sig` existiert (Paarungspflicht auf beiden Plattformen), und geladen wird nur per
TLS von github.com. Wer kryptografisch sichergehen will, prüft vor dem Start manuell mit
`gpg --verify <datei>.sig <datei>` (Schlüssel und Kommandos oben). Auf Linux übernimmt pacman die
kryptografische Prüfung beim Installieren, auf Windows fällt dieser Schritt derzeit weg.

Denkbare spätere Variante: der Updater verifiziert die `.sig` der heruntergeladenen Datei selbst,
bevor er das Setup öffnet, etwa gegen einen im App-Paket hinterlegten Release-Key (GpgME oder ein
gleichwertiger Weg). Bewusst nicht in v1 umgesetzt; sie wäre eine eigene Entscheidung mit eigenem
Schlüssel-Handling und gehört dann in ein eigenes Issue.
