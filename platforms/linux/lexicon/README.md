# Learned words (词库学习)

The rules and the words on screen come from the shared core
`OfficialPlugins/native/shared/lexicon-review`; this folder is the Linux side.

| Part | Where it runs |
| --- | --- |
| `core/` | requests, storage in the folder `lexicon-review`, the steps of one piece of work |
| `worker/` | `rimes-lexicon-worker`, a short-lived process that opens the user dictionaries |
| `../ime/src/lexicon/` | the addon: starts the worker, the daily record, the D-Bus command |
| `ui/` | the Settings page, the review window and scoring |

## How a dictionary is opened

librime keeps the user dictionaries open while people type. For each piece of
work the addon starts the worker first, waits for a moment without a composition
or a pressed key, closes its sessions, and hands the worker the lock of the user
folder. The worker does only what needs the dictionaries, gives them back, and
writes the records after typing has resumed. Scheme and switches are kept. A
worker that fails, hangs or dies gives the lock back with its last descriptor,
so the addon always opens the dictionaries again.

Deleting, importing and undoing first write the learned words as they are to
`lexicon-review/<dictionary>/backups`; without that copy nothing is changed. The
newest ten stay. Only the product's own
dictionaries in its own user folder are touched.

## Privacy

Requests name files by a random id and never travel over D-Bus with words or
paths. Files are 0600, folders 0700, and links are not followed. Scoring sends
words only, to the connector named in the confirmation.

## Tests

`ctest -R lexicon` covers the core, the work and the windows. With the shared data:

```sh
rimes-lexicon-engine-smoke <shared-data> <empty-user-folder>
RIMES_SHARED_DIR=<shared-data> dbus-run-session -- \
    rimes-lexicon-fcitx-e2e <absolute-build-dir> . test-data
```
