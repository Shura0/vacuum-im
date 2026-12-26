# Vacuum-IM — Project Reference

Quick orientation for fast investigations. Keep this file updated when the
build system or architecture changes.

## What it is

Vacuum-IM is a full-featured, cross-platform **Jabber/XMPP instant-messaging
client** written in C++/Qt. Version in tree: `1.3.0 Alpha` (see
`src/definitions/version.h`). Licensed GPLv3. Upstream:
<https://github.com/Vacuum-IM>.

The application is a **thin plugin loader**: `src/loader/main.cpp` boots a
`QApplication`, dynamically loads `libvacuumutils`, and hands control to
`PluginManager`, which discovers and wires up plugins. Nearly all user-facing
functionality lives in plugins that communicate through abstract interfaces.

## Repo layout

```
CMakeLists.txt          Top-level CMake project (Qt6, C++17)
README / INSTALL        Feature list; build requirements & commands
CHANGELOG               Versioned feature/fix log
GIGACODE.md             Legacy one-line build note (stale, qmake)
src/
  loader/               Executable "vacuum": plugin manager, about box, main()
  utils/                libvacuumutils — shared UI/util library (Jid, Message,
                        Stanza, IconStorage, WidgetManager, options, etc.)
  interfaces/           60+ pure-virtual feature interfaces (i*.h) + Q_DECLARE_INTERFACE
  definitions/          Shared constants/enums/order values, version.h, namespaces.h
  plugins/              ~75 feature plugins (see plugin_list.cmake / plugins.cmake)
  thirdparty/           Bundled zlib, minizip, idn, hunspell, idle,
                        qtlockedfile, qxtglobalshortcut
  make/                  config.cmake, translations.cmake (build helpers)
  translations/          languages.cmake + translation plumbing
  packages/              Platform packaging (windows/, macosx/)
  tools/
resources/              Icons, sounds, message styles, data resources
build/                  Local CMake build tree (git-ignored; contains scratch logs)
```

## Architecture

- **Plugin contract**: each plugin class multiply-inherits `QObject`, `IPlugin`
  (`src/interfaces/ipluginmanager.h`) and one or more feature interfaces
  (`IMessageStyleHandler`, `IRosterManager`, ...). It uses `Q_INTERFACES(...)`
  and `Q_PLUGIN_METADATA(IID "org.vacuum-im.plugins.<Name>")`.
- **Lifecycle** (`IPlugin`): `initConnections(pluginManager, &order)` →
  `initObjects()` → `initSettings()` → `startPlugin()`. Initialization order is
  controlled by `*orders.h` constants in `src/definitions/`.
- **Interfaces are versioned UUIDs**; plugins declare `implements`,
  `dependences`, and `conflicts`, and exchange services via
  `IPluginManager::pluginInterface(...)` / `pluginInstance(uuid)`.
- A plugin can set `IPluginInfo::enabledByDefault = false` to be shipped but
  start disabled in a profile without plugin settings. The loader writes its
  entry to `plugins.xml` with `enabled="false"` (so it still shows in the
  plugin setup dialog) and skips initializing it; the `vimplugin` uses this.
- **Essentials vs optional**: `plugins.cmake` groups plugins by
  `<name>_IS_ESSENTIAL`; the README lists plugins that must not be disabled
  (accountmanager, connectionmanager, mainwindow, roster*, stanza processor,
  xmppstreams, etc.).
- **Feature shape**: most features are split across several cooperating
  plugins plus a manager interface, e.g.
  - roster: `rostersmodel` (model) / `rostersview` (view) / `roster` (logic) /
    `rosterchanger` (editing)
  - messages: `stanzaprocessor` → `messageprocessor` → `messagestyles` →
    `messagewidgets` → handlers (`normalmessagehandler`, `chatmessagehandler`)
  - multi-user chat: `multiuserchat` + widgets
- **Network stack**: `xmppstreams` → `connectionmanager` → `defaultconnection`
  → `socksstreams` → `starttls` / `saslauth` / `sessionnegotiation` /
  `compress`; stream features are pluggable.

## Message history and local storage

- **One local backend at a time**: the History options page has a single
  "Local store" switch plus a format selector. `sql` → `sqlmessagestore`
  (default, `<profile>/messages.db`), `xml` → `filemessagearchive`;
  `OPV_HISTORY_LOCALFORMAT` decides which engine claims
  `DirectArchiving`/`ArchiveManagement`/`FullTextSearch`. The dormant engine
  returns no capabilities.
- **Convention: the local store is the source of truth, the XML archive is an
  export/mirror.** In `sql` mode `filemessagearchive` sleeps; in `xml` mode it
  owns the writes. XEP-0136 machinery (ArchiveReplicator, modification log,
  auto-save prefs) was removed — do not reintroduce it.
- **Single inbox**: every delivery — live stanza, XEP-0280 carbon, MAM replay,
  catch-up — enters through `MessageArchiver::submitMessage()` with
  `MDR_MESSAGE_SOURCE` set. There is exactly one write path; do not add new
  store write hooks.
- **Identity**: the origin id (`Message::id()`) is primary; XEP-0359
  `stanza-id`/`origin-id` and the MAM result id are fallbacks. `Message::stableIds()`
  is the shared identity set for both dedup and ordering. Store dedup is by
  unique indexes `(account,contact,stanza_id)` and `(account,contact,server_id)`
  with `INSERT OR IGNORE`; display dedup is `collapseSameMessages()`.
- **Ordering**: one canonical comparator — `dateTime` → `stableIds()` (the
  store row id first, so messages sharing a second keep their arrival order)
  → body. All sorts are `std::stable_sort`; internal pipeline order is
  ascending, direction is applied only when rendering. Do not add a second
  sort convention.
- **Corrections**: resolved at the row level (one visible row per chain, the
  edit keeps the original timestamp). Store rows deliberately carry no
  `<replace>` — the pencil is drawn from `IMessageStyleContentOptions::edited`.
- **Store I/O**: `StoreDatabase` owns the WAL connection; `StoreWriter` owns a
  second connection in its own thread and commits queued batches. `waitWrites()`
  is the only read barrier. FTS5 index `message_fts` (external content,
  `unicode61 remove_diacritics 2`), LIKE fallback, hidden rows filtered by a
  join. Chat reads are pinned to the store only when its `mam_range` coverage
  covers the window; uncovered windows merge MAM. Long reads are paged into
  1000-row collections instead of being cut off. Retention is configurable in
  days (`OPV_HISTORY_RETENTION_DAYS`, 0 = keep all); exit checkpoints WAL.

## Build

Only **CMake** is supported (qmake `.pro`/`.pri` files were removed).

Requirements: Qt 6.8+ (Core Gui Widgets Network Xml Sql Svg PrintSupport
Multimedia DBus LinguistTools), OpenSSL 1.1+, CMake 3.16+, C++17.
Linux extras: libidn, libXScrnSaver, zlib/minizip, hunspell|enchant|aspell
(bundled copies exist in `src/thirdparty`).

```sh
# Configure + build (Ninja)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --install build            # default prefix /usr/local
```

Notable options:
- `PLUGIN_<name>=ON|OFF` — enable/disable a plugin (e.g.
  `-DPLUGIN_adiummessagestyle=OFF`, the default; not yet ported to Qt 6).
- `SPELLCHECKER_BACKEND=HUNSPELL|ENCHANT|ASPELL|NONE`
- `INSTALL_SDK`, `INSTALL_DOCS`, `LANGS`, `FORCE_BUNDLED_MINIZIP`

CI: `.github/workflows/build.yml` builds on ubuntu-24.04 with Qt 6.8 + Ninja,
and its `deb` job builds a `.deb` on ubuntu-26.04 against the distribution Qt
(6.10) with `cpack -G DEB` (install prefix `/usr`, `CPACK_*` set in
`src/packages/package.cmake`).
`.github/workflows/windows.yml` builds a portable Windows x64 tree on a
windows-2022 runner (MSVC 2022, Qt 6.8, OpenSSL/libsrtp/Opus from vcpkg) and
uploads it as an artifact. The Qt runtime is deployed by windeployqt from
`src/packages/windows/CMakeLists.txt` during `cmake --install`.

Outputs land in `build/plugins/*.so` and `build/` (loader). Plugins install to
`<prefix>/lib/vacuum/plugins` (platform-dependent; see `src/make/config.cmake`).

## Branch / history notes

- Global shortcuts are QPA-aware since the Qt6 Wayland fix: the bundled
  `src/thirdparty/qxtglobalshortcut` dispatches at runtime - classic
  `XGrabKey` grabs for the xcb platform, and the `org.kde.kglobalaccel`
  D-Bus protocol (kglobalacceld inside KWin) for the wayland platform
  (`qxtglobalshortcut_wayland.{h,cpp}`, linked with `Qt6::DBus`). On Wayland
  the activation arrives via the component's `globalShortcutPressed` signal
  (intentionally the deprecated one - the daemon also emits the newer
  `pressed` signal, using both would double-trigger). A `QDBusArgument`
  marshalling/demarshalling pair for `QKeySequence` (wire format `(ai)`) is
  implemented in the backend and must be global-scope (ADL), not hidden in an
  anonymous namespace.
- Wayland global shortcut identity: kglobalaccel keeps the actions of
  disconnected clients with their keys assigned, so a quit application used
  to leave its keys busy. `Shortcuts::setGlobalShortcut` therefore assigns
  every shortcut a stable D-Bus action identity via
  `QxtGlobalShortcut::setActionName()` (the shortcut id, e.g.
  `global_show_roster`) - the daemon action no longer derives from the key.
  The backend unregisters the action name before registering (ghost clear),
  passes `NoAutoloading` (keys always come from the app options), sweeps the
  legacy key-derived `shortcut*` actions once per process, unregisters
  synchronously, and `Shortcuts` removes all global shortcuts on
  `aboutToQuit`. Plugins must apply the saved keys on
  `Options::optionsOpened()` - the profile is opened by the options manager's
  own `startPlugin()` and the plugin start order (QHash) is arbitrary;
  reading them in `startPlugin()` races (vimplugin does it in
  `onOptionsOpened()`, like shortcutmanager).

- Current branch: **`new-history`** — the message-handling refactoring:
  exclusive local backend, single inbox, row-level corrections, origin-id
  identity, unified ordering, async store writer, FTS5, coverage-based pinning
  and paging. All commits are local (not pushed). Base: `7774992b`.
  The earlier `qt6` branch carried the Qt 5 → Qt 6 migration; `src/utils/qtcompat.h`
  and the per-file Qt6 signal/slot renames remain in the tree.
- Other local branches: `master`, `imageviewer-plugin`, `fixed-crash`,
  `fixed-crush`. Remote `origin/dev_*` branches host feature work.
- `build/` holds many migration scratch artifacts (`qt6-*.log`, `install-qt6*`,
  `err*.txt`) — useful history, not source.

## Per-message view (branch `per-message-view`)

The classic chat view was one shared `QTextBrowser` document. The default view now renders one message per model row, each with its own `QTextDocument` painted by `MessageItemDelegate`:

- this is the only chat view; the shared `QTextBrowser` document path was removed (chat styles must implement `IMessageListStyle`; the style options preview still uses `StyleViewer`). Enable switches were removed.
- `IMessageListStyle` (`SimpleMessageStyle`) creates the view, `IMessageViewDocumentProvider` lets feature plugins address a message's document/row by id, scroll to a row and refresh a row after changes.
- Marks are rendered directly from store state in the per-row marks slot (no hidden locators). The run is wrapped in a transient `vacuum:marks` href so `alignRowMarks()` can find it, set one right tab inside the message cell padding, and clear the anchor.
- Copy uses the selected rows' raw body HTML; scroll-to-first-unread uses `scrollToMessage(id)`.

Reactions and cached inline image previews are rendered into the row directly; late receipt/displayed/reaction changes call `refreshMessage(id)`. Vim navigation works on rows (j/k/h/l, gg/G, visual yank and search over row bodies); charwise VISUAL highlights whole rows rather than partial text. Live in-place correction patches remain unavailable — a correction is already one resolved store row. All hidden message-identity tokens were removed (`messageviewrange.h` and the locators in receipts, chat markers, correction, OMEMO and reactions). List views are registered in `SimpleMessageStyle::styleWidgets()` so `onClearEmptyStyles()` cannot destroy the style while a view still uses it; the view also holds a `QPointer<SimpleMessageStyle>`.

## Conventions & gotchas

- Tabs for indentation in C++; Qt naming (`A`-prefixed args, `F`-prefixed
  members). Source is a mix of older style, so match the file you touch.
- Never leave invisible marker characters in message documents. The copyable
  message-body bounds are injected as transient U+FFF9/U+FFFA characters, the
  whole content is parsed in a single `insertHtml` (the templates are
  table-based — splitting an insertion breaks the frames that the
  `messagecorrect` in-place patches measure), and the style engine resolves
  the characters to ranges of `IMessageDocumentContextManager`
  (`registerMessageBody`/`messageBodyRanges`) removing them immediately.
  Copy paths (`TextManager::getCopyableText` with ranges) and the `vimplugin`
  query the ranges, never scan the text. Permanent invisible anchors depend
  on font glyph coverage: the old U+FFF9/U+FFFA bounds painted as glyph boxes
  on Windows (Segoe UI misses the Specials block). The mark plugins' anchors
  (U+200B..U+200D, U+2060..U+206F) are tolerated because both platforms'
  fonts cover them.
- `IPluginInfo::dependences` are **plugin UUIDs**, not interface UUIDs — e.g. the store provider is `SQLMESSAGESTORE_UUID`, while `IMESSAGESTORE_UUID` is only its interface constant. An unsatisfiable dependency silently skips the plugin at load ("Dependencies not found for plugin"); to use an optional interface, find it with `pluginInterface("I<Name>")` in `initConnections()` and guard the pointer instead of declaring a dependency.
- A plugin that registers a callback in another plugin's registry **must unregister it in its destructor**. `messagereceipts`, `messagechatmarkers` and `messagecorrect` registered `IMessageEditor` but never called `removeMessageEditor`, so a plugin restart/unload left a dangling pointer in `MessageProcessor`'s editor map and the next send crashed in a virtual call. Follow the pattern of `messagedisplayedsync`/`omemo`/`multiuserchat`, which remove their editors, style handlers and PEP handlers on destruction.
- Plugin sources are listed explicitly in each plugin's `.cmake`
  (`<name>.cmake`), not globbed — add new files there.
- New plugin scaffolding: `src/plugins/newplugin.sh` (+ `.bat`), registered in
  `src/plugins/plugin_list.cmake`.
- Build dir already contains stale `moc_predefs.h` copies checked into source
  dirs in a few places; treat `build/` as disposable.
- `.vacuum` symlink points to `~/.vacuum` (runtime profile/home dir).
- `src/libs/` holds prebuilt static/shared libs, not source.
- Message style CSS must not use keyword font sizes (`font-size: medium`) on
  wrapper elements: Qt turns them into an inherited
  `QTextFormat::FontSizeAdjustment`, which then overrides any explicit
  `font-size` on descendant spans (`QTextFormatPrivate::resolveFont()`). This
  used to silently replace the fixed size of the `messagemarkup` monospace
  ranges with the message default; the wrapper declaration is removed from the
  simple style variants for that reason.

## Fast entry points per task

| Task                       | Start here |
|----------------------------|------------|
| Startup / plugin loading   | `src/loader/main.cpp`, `src/loader/pluginmanager.cpp` |
| Add/change a feature       | matching `src/plugins/<name>/` + `src/interfaces/i<name>.h` |
| Roster behavior            | `src/plugins/roster*`, `irostermanager.h`, `irostersmodel.h` |
| Message pipeline           | `src/plugins/message*`, `imessageprocessor.h`, `imessagewidgets.h` |
| XMPP stream / connection   | `src/plugins/xmppstreams`, `connectionmanager`, `starttls`, `saslauth` |
| Shared utilities           | `src/utils/` (Jid, Stanza, Message, IconStorage, options) |
| Build/packaging            | top `CMakeLists.txt`, `src/make/`, `src/packages/` |

## Other
Do not try to install program. Ask user.
Do not write a long commit message, just one - three sentences in one string will be enough. All the text you want to write down, write in mytetra log
