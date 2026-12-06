#!/usr/bin/env python3
"""Remove duplicate messages from Vacuum-IM's local file archive.

Server archive synchronization wrote the same messages into several
collection files.  This tool keeps the oldest copy of each stanza id and
drops the later ones.  The files are edited as text so the namespace
declarations of every element stay exactly as the archive wrote them.

    python3 cleanup_archive_duplicates.py [--apply [--force]] [ARCHIVE_DIR]
    python3 cleanup_archive_duplicates.py --repair-namespaces [--apply] [ARCHIVE_DIR]

Without --apply the tool only reports what it would change.  --apply refuses
to rewrite files while Vacuum is running; --force overrides that check.
Run the tool with the application closed and start Vacuum once afterwards so
its archive database is re-synchronized with the files.
"""

import os
import re
import subprocess
import sys

MESSAGE_START = re.compile(r'^(\s*)<(from|to)\b')
MESSAGE_END = re.compile(r'^\s*</(from|to)>\s*$')
MESSAGE_ID = re.compile(r'\bid="([^"]+)"')
NS_DECL = re.compile(r'xmlns:(ns\d+)="([^"]+)"')
PREFIXED_TAG = re.compile(r'<(/?)(ns\d+):([A-Za-z_][\w.-]*)')


def vacuum_is_running():
    try:
        if os.name == "nt":
            result = subprocess.run(["tasklist", "/FI", "IMAGENAME eq vacuum.exe"],
                                    capture_output=True, text=True, check=False)
            return "vacuum.exe" in result.stdout.lower()
        result = subprocess.run(["pgrep", "-x", "vacuum"],
                                capture_output=True, text=True, check=False)
        return bool(result.stdout.strip())
    except OSError:
        return False


def collection_files(contact_dir):
    for root, _dirs, files in os.walk(contact_dir):
        for name in sorted(files):
            if name.endswith(".xml"):
                yield os.path.join(root, name)


def replace_file(path, text):
    temporary = path + ".cleanup-tmp"
    with open(temporary, "w", encoding="utf-8", newline="") as file:
        file.write(text)
    os.replace(temporary, path)


def clean_contact(contact_dir, apply):
    seen = set()
    removed = 0
    rewritten = 0
    deleted = 0

    for path in sorted(collection_files(contact_dir)):
        with open(path, encoding="utf-8") as file:
            lines = file.readlines()

        kept = []
        file_removed = 0
        index = 0
        incomplete = False
        while index < len(lines):
            match = MESSAGE_START.match(lines[index])
            if not match:
                kept.append(lines[index])
                index += 1
                continue

            indent = match.group(1)
            end = index + 1
            while end < len(lines) and not MESSAGE_END.match(lines[end]):
                end += 1
            if end == len(lines):
                incomplete = True
                break

            block = lines[index:end + 1]
            message_id = MESSAGE_ID.search(lines[index])
            if message_id and message_id.group(1) in seen:
                file_removed += 1
            else:
                if message_id:
                    seen.add(message_id.group(1))
                kept.extend(block)
            index = end + 1

        # An open collection file has no closing root element yet; leave it
        # alone instead of guessing where the last message ends.
        if incomplete or not file_removed:
            continue

        text = "".join(kept)
        if not any(MESSAGE_START.match(line) or line.lstrip().startswith("<note ")
                   for line in kept):
            if apply:
                os.remove(path)
            deleted += 1
        else:
            if apply:
                replace_file(path, text)
            rewritten += 1
        removed += file_removed

    return removed, rewritten, deleted


def repair_contact(contact_dir, apply):
    rewritten = 0
    for path in sorted(collection_files(contact_dir)):
        with open(path, encoding="utf-8") as file:
            text = file.read()
        namespaces = dict(NS_DECL.findall(text.splitlines()[0] if text else ""))
        if not namespaces:
            continue

        # Put each prefixed element back into its own default namespace:
        # cloning just the element into a message stanza drops declarations
        # that live only on the <chat> root.
        result = []
        for line in text.splitlines(keepends=True):
            if line.lstrip().startswith('<chat '):
                line = NS_DECL.sub('', line)
            line = PREFIXED_TAG.sub(
                lambda m: '<{}{}{}'.format(
                    m.group(1), m.group(3),
                    '' if m.group(1) else ' xmlns="{}"'.format(namespaces[m.group(2)]))
                    if m.group(2) in namespaces else m.group(0),
                line)
            result.append(line)
        repaired = "".join(result)
        if repaired != text:
            if apply:
                replace_file(path, repaired)
            rewritten += 1
    return rewritten


def main():
    args = [arg for arg in sys.argv[1:] if arg not in ("--apply", "--force", "--repair-namespaces")]
    apply = "--apply" in sys.argv[1:]
    force = "--force" in sys.argv[1:]
    repair = "--repair-namespaces" in sys.argv[1:]
    archive_dir = args[0] if args else os.path.expanduser("~/.vacuum/archive")

    if not os.path.isdir(archive_dir):
        print("Archive directory not found: {}".format(archive_dir))
        return 1
    if apply and not force and vacuum_is_running():
        print("Vacuum is running: close it before rewriting the archive, or pass --force")
        return 1

    accounts = []
    for account in sorted(os.listdir(archive_dir)):
        account_dir = os.path.join(archive_dir, account)
        if not os.path.isdir(account_dir):
            continue
        for contact in sorted(os.listdir(account_dir)):
            contact_dir = os.path.join(account_dir, contact)
            if os.path.isdir(contact_dir):
                accounts.append((os.path.join(account, contact), contact_dir))

    if repair:
        total = 0
        for name, contact_dir in accounts:
            count = repair_contact(contact_dir, apply)
            if count:
                print("{}: {} file(s) restored".format(name, count))
            total += count
        print("{} {} file(s)".format("Restored" if apply else "Would restore", total))
        return 0

    total_removed = total_rewritten = total_deleted = 0
    for name, contact_dir in accounts:
        removed, rewritten, deleted = clean_contact(contact_dir, apply)
        if removed:
            print("{}: removed {} duplicate message(s), {} file(s) rewritten, {} file(s) deleted"
                  .format(name, removed, rewritten, deleted))
        total_removed += removed
        total_rewritten += rewritten
        total_deleted += deleted

    mode = "Applied" if apply else "Would remove"
    print("{} {} duplicate message(s): {} file(s) rewritten, {} file(s) deleted"
          .format(mode, total_removed, total_rewritten, total_deleted))
    return 0


if __name__ == "__main__":
    sys.exit(main())
