# Changelog

## 0.2.1

- About: a long library name no longer squeezes the version and licence column, which broke them one character
  per line. Names wrap between words; version and licence stay on one line.

## 0.2.0

- Security fix: with login on, firmware and filesystem uploads (`/api/ota/firmware`, `/api/ota/fs`) are refused
  before anything is written. Before, the login was only checked after the whole upload, so an unauthenticated
  upload could still install firmware or replace the UI.
- Fix: a second upload started during an update no longer breaks the running one (it gets 409), and a client that
  disconnects mid-upload no longer leaves updates locked until restart.
- `Config::settingsNamespace` (default `webdash`): the NVS namespace for settings, 1–15 characters.
- `Config::exportSecrets` (default `true`): with `false` the settings export masks passwords; importing such a
  file keeps the device's passwords. The Backup text on the System page says which applies.
- New **About** page (after Log): project (device, firmware, `ui.author()`, `ui.project()`), libraries
  (WebDash and its dependencies with their compiled versions, plus `ui.addLibrary()`) and data attributions
  (`ui.addAttribution()`). Only `http://` and `https://` links are accepted. In the schema under `about`.
- `ui.enableTime(server, tz)`: opt-in NTP with settings for the server and time zone (dropdown of common zones
  with daylight saving rules) and a "Last time sync" value.
  SNTP starts without blocking after every WiFi connect.
- The dashboard no longer has the Status card; the WebDash version moved to the System page. The setup-mode
  banner is refreshed every 10 s on every page.

## 0.1.9

- LEDs can blink: `setLed(on, color, dim, blink)`. The browser blinks the LED 500 ms on and 500 ms off and shows
  `blinking` instead of `on`. With reduced motion the LED stays lit and the text still says `blinking`. In the
  JSON it is `{on, color, dim, blink}`.
- The LED tile no longer shows the color as `#rrggbb` text under the value.

## 0.1.8

- The System page shows PSRAM only when the board has it and the build enables it, as free / total. It used to
  read "0 KB free" without PSRAM. `/api/system` has the new field `psramTotal` (0 without PSRAM).

## 0.1.7

- Dashboard tiles keep the order they were added in (no more reordering to fill gaps). Empty cells at the end of a
  row are filled, so the lines between rows are complete.
- `.wrap()` text takes the rest of its row instead of always a new full row.
- The dashboard status box shows the library version ("WebDash", also `webdash` in `/api/system`,
  `ESP32WEBDASH_VERSION` in code).
- Fix: the setup-mode banner stayed on the page after the device had reconnected to WiFi; it now follows the
  device state.

## 0.1.6

- Dashboard layout for values: `.group(title)` (titled strips), `.span(cols)` (2–4 columns, 0 = full row),
  `.size(ValueSize::…)` and `.wrap()` for longer text.
- Fix: long text values no longer overflow into the neighbouring tiles; they end in an ellipsis.
- **Look:** one sans font throughout (monospace only in the log console and multi-line fields), a four-step type
  scale, plain dimmed box titles without the accent square, tabs aligned with the boxes, no placeholder logo
  when `logo()` isn't set. Ungrouped values now sit under a "Values" title.

## 0.1.5

- **Behaviour change:** IPv6 is now a build option, off by default. Without `-DWEBDASH_IPV6=1` there is no
  `ipv6` setting (`ui.setting("ipv6")` returns `nullptr`) and IPv6 is never enabled. Projects that use the
  setting must add the flag. A stored `ipv6` value is ignored, and importing it is reported as skipped.
- Fix: with IPv6 on, DNS servers from Router Advertisements no longer replace the DHCP DNS server, which
  broke all name resolution when those resolvers were unreachable. The DHCP server stays first.

## 0.1.4

- `showWhen(settingId, value)`: show a settings group only while another setting has a given value.
- `addSelect()` also takes the options as a `std::vector` (for lists built at runtime).

## 0.1.3

- New icons: `wave`, `antenna`, `sliders`, `plug`, `server`.

## 0.1.2

- Multi-line text settings: `addText(...).multiline(rows)` shows a full-width text box that keeps line
  breaks, e.g. for pasting a PEM certificate.

## 0.1.1

- Optional IPv6 (setting `ipv6` in the Network group, off by default): link-local and global addresses are
  logged and shown on the dashboard and System page.

## 0.1.0

First release: schema-driven web UI with settings in NVS (JSON export/import), live values (number, text,
on/off, LED, PWM, uptime), actions, OTA for firmware and UI, setup hotspot with captive portal, optional login,
log console, light/dark theme.
