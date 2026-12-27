#!/usr/bin/env bash
# Build and run the offscreen regression harnesses for the message pipeline.
# They are standalone programs: no live XMPP server or Vacuum profile needed.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build/tests"
TMP=/tmp/opencode
MOC="${MOC:-/usr/lib/qt6/libexec/moc}"

mkdir -p "$OUT/include" "$TMP"

build_and_run() {
	local name="$1" srcs="$2" mocs="$3" incs="$4" mods="$5"
	local modules="" m
	for m in $mods; do modules="$modules Qt6$m"; done
	local cflags libs
	cflags="$(pkg-config --cflags $modules)"
	libs="$(pkg-config --libs $modules)"

	local -a mocfiles=() mocargs=()
	local h base hdr
	for h in $mocs; do
		base="$(basename "$h" .h)"
		hdr="$h"
		# One executable may compile several plugins; their moc files would
		# each define qt_plugin_instance. Strip the metadata for moc only.
		if grep -q 'Q_PLUGIN_METADATA' "$h"; then
			hdr="$OUT/include/${name}_${base}.h"
			grep -v 'Q_PLUGIN_METADATA' "$h" > "$hdr"
		fi
		mocargs=(-I"$ROOT/src")
		local d
		for d in $incs; do mocargs+=(-I"$d"); done
		"$MOC" "$hdr" -o "$OUT/${name}_moc_${base}.cpp" "${mocargs[@]}"
		mocfiles+=("$OUT/${name}_moc_${base}.cpp")
	done

	local -a args=(-fPIC -std=c++17 -I"$ROOT/src" $cflags)
	for d in $incs; do args+=(-I"$d"); done
	local s
	for s in $srcs; do args+=("$s"); done
	for f in "${mocfiles[@]}"; do args+=("$f"); done
	args+=(-o "$OUT/$name" -L"$ROOT/build/src/libs" -L"$ROOT/build/plugins" -lvacuumutils
		${EXTRA_LIBS:-} -Wl,-rpath,"$ROOT/build/src/libs"
		-Wl,-rpath,"$ROOT/build/plugins" $libs)
	g++ "${args[@]}"
	"$OUT/$name"
}

H="$ROOT/tests/harnesses"
S="$ROOT/src/plugins/sqlmessagestore/storedatabase.cpp"
W="$ROOT/src/plugins/sqlmessagestore/storewriter.cpp"
SH="$ROOT/src/plugins/sqlmessagestore/storedatabase.h"
WH="$ROOT/src/plugins/sqlmessagestore/storewriter.h"
SS="$ROOT/src/plugins/sqlmessagestore/sqlmessagestore.cpp"
SSH="$ROOT/src/plugins/sqlmessagestore/sqlmessagestore.h"
SQLINC="$ROOT/src/plugins/sqlmessagestore"

echo "== message ordering =="
build_and_run message_order "$H/message_order_test.cpp" "" "" "Core Xml"
build_and_run rowid_order "$H/rowid_order_test.cpp" "" "" "Core Xml"
build_and_run burst_order "$H/burst_order_test.cpp" "" "" "Core Xml"
build_and_run muc_history_order "$H/muc_history_order_test.cpp" "" "$ROOT/src/plugins/multiuserchat" "Core Xml"

echo "== archive header equality =="
build_and_run header_equality "$H/header_equality_test.cpp" "" "" "Core Gui Widgets Xml"

echo "== XEP-0280 and shutdown =="
build_and_run carbons_security \
	"$ROOT/src/plugins/messagecarbons/messagecarbons.cpp $H/carbons_security_test.cpp" \
	"$ROOT/src/plugins/messagecarbons/messagecarbons.h" \
	"$ROOT/src/plugins/messagecarbons" "Core Gui Widgets Xml Network Sql"
build_and_run presence_error \
	"$ROOT/src/plugins/presence/presence.cpp $H/presence_error_test.cpp" \
	"$ROOT/src/plugins/presence/presence.h" \
	"$ROOT/src/plugins/presence" "Core Gui Widgets Xml Network"
build_and_run processor_null \
	"$ROOT/src/plugins/messageprocessor/messageprocessor.cpp $H/processor_null_test.cpp" \
	"$ROOT/src/plugins/messageprocessor/messageprocessor.h" \
	"$ROOT/src/plugins/messageprocessor" "Core Gui Widgets Xml Network Sql Multimedia"

echo "== history pinning =="
build_and_run pin_oldest \
	"$ROOT/src/plugins/chatmessagehandler/chatmessagehandler.cpp $H/pin_oldest_test.cpp" \
	"$ROOT/src/plugins/chatmessagehandler/chatmessagehandler.h" \
	"$ROOT/src/plugins/chatmessagehandler" "Core Gui Widgets Xml Network Sql Svg"

echo "== OMEMO rebuild roles =="
build_and_run omemo_roles "$H/omemo_roles_test.cpp" "" "$ROOT/src/plugins/omemo" "Core Gui Widgets Xml"
build_and_run omemo_status "$H/omemo_status_test.cpp" "" "$ROOT/src/plugins/omemo" "Core Xml"
build_and_run mark_gate "$H/message_mark_gate_test.cpp" "" "$ROOT/src/utils" "Core Xml"

echo "== per-message view prototype =="
build_and_run per_message_view "$H/per_message_view_test.cpp" "" "" "Core Gui Widgets Xml"
VACUUM_SRC="$ROOT" EXTRA_LIBS="-lsimplemessagestyle" build_and_run per_message_render \
	"$H/per_message_render_test.cpp" "" \
	"$ROOT/src/plugins/simplemessagestyle" "Core Gui Widgets Xml Network"


echo "== image cache fast path =="
build_and_run image_cache_manifest \
	"$ROOT/src/plugins/imageviewer/cachemanager.cpp $H/image_cache_manifest_test.cpp" \
	"$ROOT/src/plugins/imageviewer/cachemanager.h" \
	"$ROOT/src/plugins/imageviewer $ROOT/src/utils" "Core Gui Widgets Xml"

echo "== edited pencil =="
build_and_run edited_mark \
	"$ROOT/src/plugins/messagecorrect/messagecorrect.cpp $SS $S $W $H/edited_mark_test.cpp" \
	"$ROOT/src/plugins/messagecorrect/messagecorrect.h $SSH $SH $WH" \
	"$ROOT/src/plugins/messagecorrect $SQLINC" "Core Gui Widgets Xml Sql Network DBus"

echo "== OMEMO plaintext cache scoping =="
build_and_run cached_scope "$S $H/cached_message_scope_test.cpp" "$SH" "$SQLINC" "Core Sql Xml"
build_and_run omemo_cache_key "$H/omemocachekey_test.cpp" "" "$ROOT/src/plugins/omemo" "Core Xml"

echo "== correction chains and text search =="
build_and_run chain_corrections "$S $H/chain_corrections_test.cpp" "$SH" "$SQLINC" "Core Sql Xml"

echo "== store writer and safety cap =="
build_and_run store_writer "$S $W $H/store_writer_test.cpp" "$SH $WH" \
	"$SQLINC" "Core Sql Xml"
build_and_run flush_timer "$SS $S $W $H/flush_timer_test.cpp" "$SSH $SH $WH" \
	"$SQLINC" "Core Gui Widgets Xml Sql Network DBus"
build_and_run fts "$S $H/fts_test.cpp" "$SH" "$SQLINC" "Core Sql Xml"
build_and_run store_pending "$SS $S $W $H/store_pending_test.cpp" "$SSH $SH $WH" \
	"$SQLINC" "Core Gui Widgets Xml Sql Network DBus"
build_and_run oldest_row "$S $H/oldest_row_test.cpp" "$SH" "$SQLINC" "Core Sql Xml"
build_and_run mark_dedup "$S $H/mark_dedup_test.cpp" "$SH" "$SQLINC" "Core Sql Xml"
build_and_run mark_columns "$S $H/mark_columns_test.cpp" "$SH" "$SQLINC" "Core Sql Xml"
build_and_run mark_migration "$SS $S $W $H/mark_migration_test.cpp" "$SSH $SH $WH" "$SQLINC" "Core Gui Widgets Xml Sql Network DBus"
build_and_run retention "$S $H/retention_test.cpp" "$SH" "$SQLINC" "Core Sql Xml"
build_and_run store_paging "$SS $S $W $H/store_paging_test.cpp" "$SSH $SH $WH" \
	"$SQLINC" "Core Gui Widgets Xml Sql Network DBus"

echo "ALL HARNESS CHECKS PASSED"
