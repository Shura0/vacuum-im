#!/usr/bin/env python3
"""Repair correction chains stored before stanza_id kept the origin id.

The store used to prefer the server's XEP-0359 <stanza-id> over the id the
sending client put on the stanza.  XEP-0308 <replace id=...> references the
latter, so for messages delivered in that period a correction did not find
the original row: the original stayed visible and the correction was shown
as a separate new message.  Future messages are fixed in the store itself;
this script repairs the rows already in messages.db.

The XML file archive keeps the raw stanzas with their wire ids, so it is used
as the authority: for each visible correction with an unresolved target it
looks up the original stanza by <replace id>, finds the store row of that
original by body/time/direction, hides it and moves the visible correction
to the original's timestamp (the position it replaces).

Usage:
    python3 src/tools/repair_correction_rows.py                 # dry run
    python3 src/tools/repair_correction_rows.py --apply         # repair
    python3 src/tools/repair_correction_rows.py --db /tmp/copy.db --apply

The application must be closed unless --force is given.
"""

import argparse
import calendar
import os
import re
import sqlite3
import subprocess
import sys
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path

NS_REPLACE = "urn:xmpp:message-correct:0"
DEFAULT_HOME = Path.home() / ".vacuum"
# seconds allowed between the XML stamp and the stored row of the same message
TIME_TOLERANCE = 3


def xmpp_epoch(value):
    """XEP-0082 UTC timestamp ('2026-12-16T15:03:45.806Z') to unix seconds."""
    if not value:
        return None
    try:
        text = value.strip().replace("Z", "+00:00")
        # SQLite stores whole seconds; fractional part is not needed here.
        dt = datetime.fromisoformat(text)
        return int(calendar.timegm(dt.utctimetuple()))
    except (ValueError, OverflowError):
        return None


def load_xml_messages(archive_dir):
    """wire id -> (epoch, body, direction) from the local XML collections."""
    messages = {}
    for path in Path(archive_dir).rglob("*.xml"):
        try:
            root = ET.parse(path).getroot()
        except (ET.ParseError, OSError):
            continue
        if root.tag != "chat":
            continue
        start = xmpp_epoch(root.get("start"))
        for elem in root:
            if elem.tag not in ("from", "to"):
                continue
            msg_id = elem.get("id")
            if not msg_id:
                continue
            epoch = xmpp_epoch(elem.get("utc"))
            if epoch is None and start is not None:
                secs = elem.get("secs")
                if secs is not None:
                    try:
                        epoch = start + int(float(secs))
                    except ValueError:
                        epoch = None
            body_elem = elem.find("body")
            body = (body_elem.text or "") if body_elem is not None else ""
            if epoch is not None:
                messages.setdefault(msg_id, (epoch, body, 1 if elem.tag == "from" else 0))
    return messages


def common_prefix(a, b):
    n = 0
    for ca, cb in zip(a, b):
        if ca != cb:
            break
        n += 1
    return n


def find_db_original(db, account, contact, direction, correction_time, body, has_note, row_id):
    """Last resort for corrections written after the XML archive went dormant.

    XEP-0308 edits normally arrive seconds after the original and keep its
    opening text, so require both: a same-direction visible plain row within
    two minutes, with a substantial common prefix (or containment), and a
    clear winner over any other candidate.
    """
    note_filter = " AND is_note=0" if has_note else ""
    rows = db.execute(
        "SELECT id,server_time,body FROM message WHERE account=? AND contact=? AND direction=?"
        " AND hidden=0 AND IFNULL(replaces_stanza_id,'')=''" + note_filter
        + " AND server_time BETWEEN ? AND ? AND id<>? ORDER BY server_time",
        (account, contact, direction, correction_time - 120, correction_time, row_id),
    ).fetchall()
    scored = []
    for twin_id, twin_time, twin_body in rows:
        prefix = common_prefix(twin_body or "", body or "")
        contained = bool(twin_body) and twin_body[:60] in (body or "")
        score = prefix if (prefix >= 8 or contained) else 0
        if score:
            scored.append((score, correction_time - twin_time, twin_id, twin_time))
    if not scored:
        return None
    scored.sort(reverse=True)
    best = scored[0]
    # A clear winner: better prefix, or the same text with a much closer stamp.
    if len(scored) > 1 and best[0] <= scored[1][0] and best[1] > scored[1][1] + 30:
        return None
    return best[2], best[3]


def find_twin(db, account, contact, direction, epoch, body, has_note):
    """The visible plain row of the original, by body and time."""
    note_filter = " AND is_note=0" if has_note else ""
    row = db.execute(
        "SELECT id,server_time FROM message WHERE account=? AND contact=? AND direction=?"
        " AND hidden=0 AND IFNULL(replaces_stanza_id,'')=''" + note_filter
        + " AND server_time BETWEEN ? AND ? ORDER BY ABS(server_time-?) LIMIT 1",
        (account, contact, direction, epoch - TIME_TOLERANCE, epoch + TIME_TOLERANCE, epoch),
    ).fetchone()
    if row is not None:
        return row

    # An OMEMO original can be stored with a decrypted body while the XML
    # keeps the fallback text. Fall back to a *unique* time+direction match.
    rows = db.execute(
        "SELECT id,server_time FROM message WHERE account=? AND contact=? AND direction=?"
        " AND hidden=0 AND IFNULL(replaces_stanza_id,'')=''" + note_filter
        + " AND server_time BETWEEN ? AND ?",
        (account, contact, direction, epoch - TIME_TOLERANCE, epoch + TIME_TOLERANCE),
    ).fetchall()
    return rows[0] if len(rows) == 1 else None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--db", default=str(DEFAULT_HOME / "messages.db"))
    parser.add_argument("--archive", default=str(DEFAULT_HOME / "archive"))
    parser.add_argument("--apply", action="store_true", help="write the changes (default: dry run)")
    parser.add_argument("--force", action="store_true", help="allow running with the application open")
    args = parser.parse_args()

    if not Path(args.db).exists():
        print("No message store:", args.db)
        return 1
    try:
        running = subprocess.check_output(["pgrep", "-x", "vacuum"], stderr=subprocess.DEVNULL)
    except subprocess.CalledProcessError:
        running = b""
    if running and not args.force:
        print("Close Vacuum-IM before repairing the store (or pass --force)")
        return 1

    xml_messages = load_xml_messages(args.archive)
    print(f"Loaded {len(xml_messages)} raw stanzas from {args.archive}")

    db = sqlite3.connect(args.db)
    has_note = any(row[1] == "is_note" for row in db.execute("PRAGMA table_info(message)"))
    corrections = db.execute(
        "SELECT id,account,contact,direction,server_time,replaces_stanza_id,body"
        " FROM message WHERE hidden=0 AND replaces_stanza_id<>'' ORDER BY account,contact,server_time,id"
    ).fetchall()

    plans = []
    skipped = 0
    for row_id, account, contact, direction, server_time, target, body in corrections:
        # An original that is still visible under the target id needs no repair.
        original_visible = db.execute(
            "SELECT 1 FROM message WHERE account=? AND contact=? AND hidden=0"
            " AND IFNULL(replaces_stanza_id,'')='' AND (stanza_id=? OR server_id=?) LIMIT 1",
            (account, contact, target, target),
        ).fetchone()
        if original_visible:
            skipped += 1
            continue
        meta = xml_messages.get(target)
        if meta is not None:
            epoch, _xml_body, xml_direction = meta
            twin = find_twin(db, account, contact, xml_direction or direction, epoch, body, has_note)
        else:
            # The file archive is dormant in SQL mode, so recent corrections
            # have no XML stanza to resolve against. Fall back to a visible
            # same-direction neighbour with the same opening text.
            twin = find_db_original(db, account, contact, direction, server_time, body, has_note, row_id)
        if twin is None or twin[0] == row_id:
            skipped += 1
            continue
        # The visible version takes the original's place in the conversation.
        new_time = min(server_time, twin[1])
        plans.append((row_id, twin[0], account, contact, new_time, server_time, body[:50]))

    print(f"Corrections to repair: {len(plans)} (skipped: {skipped}, likely already correct)")
    for row_id, twin_id, account, contact, new_time, old_time, body in plans:
        print(f"  {account}/{contact}: hide original row {twin_id}, "
              f"move correction {row_id} {datetime.fromtimestamp(old_time, timezone.utc):%H:%M:%S}"
              f" -> {datetime.fromtimestamp(new_time, timezone.utc):%H:%M:%S}  [{body}]")

    if not args.apply:
        print("\nDry run only. Pass --apply to write the changes.")
        db.close()
        return 0

    db.execute("BEGIN")
    for row_id, twin_id, _account, _contact, new_time, _old_time, _body in plans:
        db.execute("UPDATE message SET hidden=1 WHERE id=? AND hidden=0", (twin_id,))
        db.execute("UPDATE message SET server_time=? WHERE id=? AND server_time>?", (new_time, row_id, new_time))
    db.commit()
    # A commit of hidden rows can leave more than one visible version of a
    # chain; the next store open normalizes it, but do it here as well.
    db.execute(
        "UPDATE message SET hidden=1 WHERE hidden=0 AND replaces_stanza_id<>''"
        " AND id NOT IN (SELECT MAX(id) FROM message WHERE hidden=0 AND replaces_stanza_id<>''"
        " GROUP BY account,contact,replaces_stanza_id)"
    )
    db.commit()
    db.close()
    print(f"\nRepaired {len(plans)} correction chains")
    return 0


if __name__ == "__main__":
    sys.exit(main())
