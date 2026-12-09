# Changelog

## Unreleased

- Aion now backs up your plans automatically: once a day on first start after 24 hours without a backup, and before every app update that changes the database. Snapshots live in `~/.local/share/aion/backups/` and are readable only by your user.
- The settings page has a new **Data backup** section: create a backup by hand, browse the stored snapshots, restore any of them (with a confirmation that explains what would be lost), or open the backup folder to copy snapshots off the machine.
- Restoring keeps the state it replaces as a "Before restore" snapshot, so a restore can itself be undone; backups from newer app versions are refused instead of downgraded.

Manual check for the owner: start Aion with an empty data dir (e.g. `XDG_DATA_HOME=$(mktemp -d) aion`), confirm a backup appears under `backups/`, click **Create backup now** in Settings → Data backup, open **Manage backups…**, restore the newest entry, and verify the app restarts showing the restored state plus a "Restored from …" banner.
