# Vacuum-IM 1.5 is here

**January 1, 2027**

We're happy to announce Vacuum-IM 1.5.0 — a big new release of our free, plugin-powered XMPP/Jabber desktop client. It's the first release built on Qt 6, and it brings calling, a fresh history engine, a livelier chat and proper Wayland support, plus a portable Windows build.

## What's new

### Calling, the easy way

You can now make voice and video calls right from Vacuum-IM. A call rings on all of your contact's devices and stops ringing on your other devices as soon as you answer or decline. Calls get through home routers and strict mobile networks, audio is encrypted, and there's echo cancellation, microphone and speaker selection, ringtones and call sounds. Video and screen sharing are still experimental, but they work — and after a call you'll find a short note about it in your chat history.

### A history that keeps up

Local message history has been rebuilt from scratch. Messages live in a fast SQLite database (the old XML archive is still available if you prefer it), full-text search is instant and handles Russian nicely, edited messages are shown correctly, and syncing with the server happens in the background without freezing the window. You can also set old messages to expire automatically.

### A livelier chat

Each message is now rendered on its own, so images, reactions, read marks and edits update smoothly without disturbing the rest of the conversation. You get delivery and read indicators, message editing, emoji reactions in private and group chats, Markdown-style links and emphasis, file uploads, paste-an-image-to-send and inline image previews. Copying text gives you just the message itself, without timestamps or badges.

### Privacy and multiple devices

OMEMO encryption is much friendlier now: there's a per-account settings page, device management, a strict trust mode, and a warning if a contact's device key changes. You can send encrypted files too. Read state also syncs between your devices, so if you read a chat on your phone, Vacuum-IM clears the unread marker.

### Vim mode

For keyboard fans, the optional Vim plugin now works in chats and the contact list: modal navigation, visual copy, chat search, `:chat`, `:call`, `:vcall` and `gx` to open the link under the cursor. It's opt-in when building from source.

### The short version of "under the hood"

Vacuum-IM now runs on Qt 6 and works natively on both X11 and Wayland, including global shortcuts. There are also plenty of fixes for certificate checks, notifications, plugin reloads, Windows audio and general stability.

## Get it

Vacuum-IM 1.5.0 is available now on GitHub: <https://github.com/Shura0/vacuum-im/releases/tag/v1.5.0>

- a `.deb` package for Debian/Ubuntu;
- a portable Windows x64 archive.

The source code is GPLv3: <https://github.com/Vacuum-IM> and <https://github.com/Shura0/vacuum-im>.  
Jabber conference: `vacuum@groups.xmmg.ru`

## About Vacuum-IM

Vacuum-IM is a free, cross-platform XMPP/Jabber desktop client written in C++ and Qt. Its core is just a small plugin loader, so chats, history, calls and encryption are all provided by plugins that can be switched on or off as needed.
