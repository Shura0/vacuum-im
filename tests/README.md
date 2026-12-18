# Offscreen regression harnesses

Small standalone programs that exercise the message pipeline without a live
XMPP server or a Vacuum profile: comparator and same-second ordering, MUC
history render order, XEP-0280 sender verification, shutdown behavior, history
pinning, the edited pencil, contact-scoped OMEMO plaintext recovery and cache
keys, the store writer, FTS5, retention-independent reads, paging and
concurrent history reads.

The harnesses live in `harnesses/`; `run.sh` builds them against the current
tree's `build/src/libs/libvacuumutils.so` and the plugin sources they need,
then runs each one. They use temporary SQLite databases under `/tmp/opencode`.

```sh
cmake --build build        # libvacuumutils must exist
./tests/run.sh
```

A harness may use `#define private public` on a plugin header to drive a
private helper directly — that is intentional for white-box regression
checks, not a pattern for production code. The script strips
`Q_PLUGIN_METADATA` from moc input so several plugins can be linked into one
executable without duplicate `qt_plugin_instance` symbols.
