# Changelog

## Unreleased

- Aion now backs up your plans automatically: once a day on first start after 24 hours without a backup, and before every app update that changes the database. Snapshots live in `~/.local/share/aion/backups/` and are readable only by your user.
- The settings page has a new **Data backup** section: create a backup by hand, browse the stored snapshots, restore any of them (with a confirmation that explains what would be lost), or open the backup folder to copy snapshots off the machine.
- Restoring keeps the state it replaces as a "Before restore" snapshot, so a restore can itself be undone; backups from newer app versions are refused instead of downgraded.
- Fixed the **Open folder** button in the data backup settings clicking into nothing on systems without a file-manager association: Aion now checks whether the first attempt worked, falls back to opening the directory directly, and shows "Could not open the backup folder." under the buttons when even that fails — never silence again. Manual check: Settings → Data backup → **Open folder**; your file manager opens at the backups directory, or the message appears if nothing on the system can show folders.
- Aion can now offer pre-release updates named `X.Y.Z-rcN` (release candidates) in addition to the old `X.Y.Z-experimental.N` builds. Release candidates are newer than any experimental build of the same version and older than the final release, and they only appear if you opted into the experimental channel. Manual check for this feature: `bin/release --dry-run 0.1.6-rc1` on `experimental` must print `pkgver -> 0.1.6rc1` and tag `v0.1.6-rc1`, while malformed forms like `-RC1`, `-rc0` or `-rc1.2` are refused; `./tests/run.sh` covers both the updater ordering (`0.1.5-experimental.2 < 0.1.5-rc1 < 0.1.5`) and these guards.
- The automatic checks around your data backups now run reliably at any time of day.

Manual check for the owner: start Aion with an empty data dir (e.g. `XDG_DATA_HOME=$(mktemp -d) aion`), confirm a backup appears under `backups/`, click **Create backup now** in Settings → Data backup, open **Manage backups…**, restore the newest entry, and verify the app restarts showing the restored state plus a "Restored from …" banner.
