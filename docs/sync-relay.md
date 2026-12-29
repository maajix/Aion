# Das Sync-Relay (`aion-syncserver`)

Das Relay ist der kleine Netzwerk-Begleiter von Aion für die Gerätesynchronisation
([issue #35](https://github.com/maajix/Aion/issues/35)). Es ist **nur ein Hand-off-Puffer**:
Es nimmt Änderungen entgegen und löscht sie, sobald *alle* gekoppelten Geräte sie bestätigt
haben. Deine Geräte bleiben der einzige dauerhafte Speicher (local-first) — auf dem Relay
liegt nichts, was nicht bald weg sein darf.

## Download und Start

Der Relay läuft **eigenständig**: Er braucht weder eine Aion-Installation noch ein
installiertes Qt6 auf dem Rechner. Das Paket heißt `aion-syncserver-linux-x86_64.tar.zst`
und hängt ab dem nächsten Release-Schnitt als signiertes Asset (`.sig`) an den
[Releases](https://github.com/maajix/Aion/releases); vorher gibt es denselben Stand als
CI-Artefakt `aion-syncserver-linux-x86_64` jedes experimental-Laufs. Auspacken und starten:

```sh
tar --zstd -xf aion-syncserver-linux-x86_64.tar.zst
cd aion-syncserver-linux-x86_64
./aion-syncserver /pfad/zum/datenordner
```

Der Launcher im Paket zeigt dem System die mitgelieferten Bibliotheken und Qt-Plugins
(Relativ zum Paket, kein Umweg über das System). Der Datenordner wird angelegt und enthält
nur `relay.db` — die Pufferdatenbank. Ohne Argument nimmt der Relay `aion-sync-data` im
aktuellen Verzeichnis.

Optionen (`--help` für alles):

| Option | Bedeutung | Standard |
| --- | --- | --- |
| `<datenordner>` (Positionsargument) | Speicherort der Pufferdatenbank | `./aion-sync-data` |
| `-b`, `--bind <adresse>` | Listen-Adresse | `127.0.0.1` |
| `-p`, `--port <port>` | TCP-Port | `8456` |
| `-c`, `--cert <pem>` / `-k`, `--key <pem>` | Selbstsigniertes TLS-Zertifikat und Schlüssel | ohne → HTTP |

## Pairing

Beim Start druckt der Relay in den Log:

```
listening on 127.0.0.1 8456 (plain HTTP — loopback only!)
pairing code (one-time): 564891
```

Der **sechsstellige Code** wird in Aion unter *Einstellungen → Sync server* zusammen mit
der Adresse des Relays eingetragen. Er ist einmalig: Nach jedem erfolgreichen Pairing
rotiert er, und der neue erscheint im Log als `next pairing code (one-time): …`. Innerhalb
eines Datenordners übersteht ein unbenutzter Code einen Neustart — derselbe Rechner,
derselbe Ordner, derselbe Code.

## Was gespeichert wird — die Hand-off-Puffer-Semantik

- Eine Änderung bleibt so lange auf dem Server, bis **jedes registrierte Gerät** sie
  bestätigt hat. Die Löschgrenze ist der kleinste Cursor aller Geräte; erst darüber liegende
  Änderungen bleiben stehen.
- **Ein Offline-Gerät hält den Puffer** zuverlässig fest: Solange es registriert ist, wird
  nichts vor seinem Cursor gelöscht. Entfernt wird es nie automatisch — nur über ein
  ausdrückliches Entfernen (in Aion *Entkoppeln*, beziehungsweise der API-Punkt
  `/devices/remove`). Das setzt die Löschgrenze frei, solange danach mindestens zwei Geräte
  registriert bleiben; bleibt nur ein einziges Gerät übrig, gilt weiter die
  Einzelgerät-Retention (Sonderfall unten) und der Relay behält den Puffer für das nächste
  beitretende Gerät.
- Sonderfall Einzelbetrieb (issue #60): Solange **weniger als zwei** Geräte registriert
  sind, löscht der Relay überhaupt nichts — ein später beitretendes zweites Gerät soll die
  Zeit vor seiner Existenz nachbauen können. Erst ab zwei Geräten greift die
  Konsum-Löschung.
- Jedes gekoppelte Gerät bekommt ein **permanent reserviertes id-Feld** (`Index × 2^40`).
  Der Zähler steigt nur; entfernt man ein Gerät und koppelt es erneut an, erhält es einen
  neuen Bereich — alte Nummern werden nie wiederverwendet und zwei Geräte können sich so
  niemals in die Zahlen greifen.

## Status und Rückstand

`GET /status` (mit dem Geräte-Token authentifiziert) liefert pro Gerät den Namen, den
letzten Kontakt und den **Rückstand** `behind = head − cursor` — also wie viele Änderungen
es noch nicht gesehen hat — dazu global, ob alle synchron sind (`complete`) und wie lange
die älteste ungeklärte Änderung schon wartet (`oldest_pending_age_ms`). Aion fragt diesen
Stand beim Pairing ab: Hält der Relay schon Daten eines anderen Geräts, bleiben eigene
Bestandsdaten lokal statt sie in eine fremde Historie zu laden (issue #60); die Statuszeile
des Sync-Bereichs zeigt danach Synchronisationsstand und Rückmeldungen der letzten Runde.

## Veralteter Cursor: `cursor_below_floor`

Will ein Gerät Änderungen ab einem Cursor abrufen, die der Relay bereits gelöscht hat
(`GET /pull?since=` unterhalb der Löschgrenze), antwortet er mit **HTTP 409** und der
Fehlermeldung `cursor_below_floor` — niemals mit einer halben Antwort, die stillschweigend
Daten überspringt. Aion meldet dann: *„The relay already discarded changes this device never
saw — bootstrap it from a paired device, then pair again.“* Der Weg zurück führt über eine
Bestandsübertragung von einem gekoppelten Gerät.

## TLS und Pinning

Für den LAN-Betrieb gehören Zertifikat und Schlüssel dazu — ohne sie bedient der Relay
pures HTTP, was nur auf dem Loopback-Adapter vertretbar ist (der Log weist ausdrücklich
darauf hin). Selbstsigniert reicht: Der Client **pinnt** beim Pairing den SHA-256-Fingerabdruck
des Zertifikats; bei jeder späteren Runde muss exakt dasselbe Zertifikat erscheinen, sonst
bricht Aion mit dem Hinweis auf einen möglichen Impostor ab. Ein beliebiges
selbstsigniertes Paar erzeugt etwa:

```sh
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -days 3650 -nodes \
  -keyout server-key.pem -out server.pem -subj "/CN=aion-relay"
```

Der Relay akzeptiert RSA- und EC-Schlüssel im PEM-Format. Das Pairing sollte über ein
Netzwerk geschehen, dem man in diesem Moment vertraut — das Anpinnen schützt vor allem die
Zeit *nach* dem Pairing.

## LAN-Betrieb und Firewall

Standardmäßig lauscht der Relay nur auf `127.0.0.1`. Für Geräte im Netzwerk:

```sh
./aion-syncserver --bind 0.0.0.0 --port 8456 --cert server.pem --key server-key.pem /pfad/zum/datenordner
```

Die Firewall des Relay-Rechners muss dann TCP `8456` (oder den gewählten Port) für das
eigene LAN durchlassen — nur so erreichen die Geräte ihn. Beispiel für systemd:

```ini
[Unit]
Description=Aion sync relay
After=network.target

[Service]
ExecStart=/opt/aion-syncserver/aion-syncserver --bind 0.0.0.0 --cert /etc/aion-sync/server.pem --key /etc/aion-sync/server-key.pem /var/lib/aion-sync
DynamicUser=yes
StateDirectory=aion-sync
Restart=on-failure

[Install]
WantedBy=multi-user.target
```

## API-Überblick

JSON über HTTP (TLS, wenn konfiguriert). Alle Endpunkte außer `/pair` verlangen
`Authorization: Bearer <token>`. Die Protokollversion steht im Feld `protocol` der
Erfolgs-Payloads von `/pair`, `/pull` und `/status`; Fehlerantworten (401, 403, 400, 404,
409, 413) führen das Feld nicht. Ein Client, der per `X-Aion-Sync-Protocol` eine andere
Version ankündigt, bekommt HTTP 426 mit `server_protocol` und `client_protocol` —
halbeinhalb kompatible Synchronisationen gibt es nicht. Anfragen über 1 MiB werden
abgewiesen (413).

| Endpunkt | Zweck |
| --- | --- |
| `POST /pair` `{name, code}` | Pairing mit dem Einmal-Code; liefert `device_id`, `token` und `id_base` (reservierter id-Bereich) |
| `POST /push` `{ops:[…]}` | Änderungen einstellen; Duplikate werden erkannt, nicht zweimal gepuffert |
| `GET /pull?since=<seq>` | Wiederholbarer at-least-once-Zustrom ab `seq`; darunter → 409 `cursor_below_floor` |
| `POST /ack` `{cursor}` | Bestätigen bis `cursor`; danach räumt der Relay auf, was alle haben |
| `GET /status` | Registry: Rückstand je Gerät, älteste wartende Änderung, vollständig? |
| `POST /running` `{task, since}` | Info-Kanal für laufende Sessions — schreibt nichts in den Puffer und blockiert die Löschung nie |
| `POST /devices/remove` `{id}` | Ausdrückliches Entfernen; setzt die Löschgrenze frei, sofern danach mindestens zwei Geräte registriert bleiben |

## Selbst bauen

```sh
qmake6 syncserver.pro && make -j4    # Binary: ./aion-syncserver
```

Der Relay braucht nur Qt Network + SQL (keine GUI-Bibliotheken). Das Szenario-Testensemble
deckt alles oben Beschriebene ab: `tests/run.sh syncserver`. Ein portables, eigenständig
lauffähiges Paket erzeugt `bin/package-syncserver` aus dem Build-Verzeichnis — dasselbe
Skript, das im CI das Release-Artefakt baut.
