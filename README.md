# hyprsnapedge

A [Hyprland](https://hyprland.org/) plugin that tells you which screen-edge zone a dragged window is over, while it is dragged.

<!-- A screenshot or a GIF of a window dragged to an edge, with the preview on screen, goes here. -->

While a floating window is moved with the pointer, hyprsnapedge follows the pointer along the edges of its monitor. When the pointer enters a band along an edge or a corner, the plugin names the zone (`left`, `right`, `top`, `tl`, `tr`, `bl`, `br`) and your Lua config answers with the rectangle the window would take. The plugin then announces that rectangle on Hyprland's event socket, so a shell or a panel can draw a preview of it before the button is released.

The plugin decides nothing about geometry. It knows only the bands along the edges; every rectangle comes from your Lua config, which knows the usable area of the monitor (bars, docks, gaps) at that moment. It moves no window: snapping on release is up to your config.

It is the edge-snap part of the [Hyprnux](https://github.com/hyprnux) desktop, and has no dependency on it.

## Installation

### hyprpm (recommended)

Builds against your exact Hyprland version, no ABI mismatch headaches:

```bash
hyprpm add https://github.com/hyprnux/hyprsnapedge
hyprpm enable hyprsnapedge
```

hyprpm installs the release of the plugin made for your Hyprland when it has one, and builds the development branch otherwise.

### Hyprnux package

On Hyprnux, or on any Arch system that has the Hyprnux repository (added below), the `hyprsnapedge` package is rebuilt with every Hyprland update:

```bash
sudo pacman -S hyprsnapedge
```

The plugin is installed at `/usr/lib/hyprsnapedge/hyprsnapedge.so`. Hyprnux loads it by itself; elsewhere, load it from your config:

```lua
hl.plugin.load("/usr/lib/hyprsnapedge/hyprsnapedge.so")
```

### Pre-built release

Grab `hyprsnapedge.so` from [Releases](https://github.com/hyprnux/hyprsnapedge/releases/latest). Each release was built for one Hyprland release; its notes say which. Load it with `hyprctl plugin load /path/to/hyprsnapedge.so`, or from your config with `hl.plugin.load("/path/to/hyprsnapedge.so")`.

To build it yourself, see [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## Add the Hyprnux repository

Hyprnux has its own pacman repository, named `hyprnux-testing`. It is signed, so pacman can check every package. You add it once per machine, in three steps:

1. **Show the key and check the fingerprint.** Get the repository key and look at it:

   ```bash
   curl -fsSLO https://www.hyprnux.org/hyprnux.gpg
   gpg --show-keys hyprnux.gpg
   ```

   `pub` is the first line of the key's description; the line under it must read:

   ```text
   BF3FA18AE63F226028A83A2E3DA59F85B9821E2C
   ```

   That line is the key's fingerprint, its identifier. If yours is different, stop.

2. **Trust the key.** Tell pacman to trust it:

   ```bash wrap
   sudo pacman-key --add hyprnux.gpg
   sudo pacman-key --lsign-key BF3FA18AE63F226028A83A2E3DA59F85B9821E2C
   ```

3. **Add the repository to `pacman.conf`.** Add this to `/etc/pacman.conf`, above the line `[core]`. Hyprnux's own packages are found first, because pacman takes a package from the first repository that has it.

   ```ini
   [hyprnux-testing]
   SigLevel = Required DatabaseRequired
   Server = https://repo.hyprnux.org/$repo/os/$arch
   ```

## Usage

The plugin names a zone; your Lua config decides what to do with it. A Lua event, two Lua functions and an event on socket2:

```
Lua event  hyprsnapedge.zone(window, monitor, name)   the pointer's zone or monitor changed
Lua event  hyprsnapedge.drop(window, monitor, name)   the drag ended (sent a moment later, never inside the drag's own end)
Lua call   hl.plugin.hyprsnapedge.configure(band, corner)       thickness of the edge band and size of the corners, in pixels
Lua call   hl.plugin.hyprsnapedge.preview(monitor, x, y, w, h)  show the preview of a rectangle, in layout pixels
Lua call   hl.plugin.hyprsnapedge.preview_off()                 hide it
socket2    hyprsnapedge>>preview,MONITOR,X,Y,W,H   X and Y relative to that monitor
socket2    hyprsnapedge>>off                       also sent when the plugin unloads
```

### Zones

`name` is one of `left right top tl tr bl br none`, a closed set: `top` is the maximized window, `tl tr bl br` are the corners and `none` is anywhere else, including the bottom edge away from the corners (a dock sits there). Only a floating window that is being moved gets a zone; a resize or a tiled window gets none.

### Configuration

The defaults are a 16 pixel band along the edges and 96 pixel corners. `configure(band, corner)` changes them.

`preview` is accepted only while a drag is in a zone, and only for the monitor the pointer is on: a Lua call cannot put a preview on screen that no drag asked for, nor leave one after the drag. The preview goes off by itself when the drag ends, when the window closes, when the monitor goes away and before a config reload.

### Example

```lua
hl.plugin.load("/path/to/hyprsnapedge.so")

-- zone_rect(monitor, name) is yours: the rectangle, in layout pixels, that a window would take in
-- that zone on that monitor (bars and gaps taken into account), or nil when the zone gets no
-- preview.
hl.on("hyprsnapedge.zone", function(window, monitor, name)
    local r = zone_rect(monitor, name)
    if r then
        hl.plugin.hyprsnapedge.preview(monitor.name, r.x, r.y, r.w, r.h)
    else
        hl.plugin.hyprsnapedge.preview_off()
    end
end)
```

Your config can be reloaded at any time: the events keep reaching `hl.on`.

### From a shell or a panel

A client of the event socket reads the same information without Lua:

```bash
socat -u UNIX-CONNECT:"$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.socket2.sock" - | grep '^hyprsnapedge>>'
```

## Compatibility

A Hyprland plugin is built against one Hyprland's headers, so hyprsnapedge follows Hyprland's releases: each Hyprland minor release (0.57, ...) has a branch and its own builds.

hyprsnapedge checks, when it loads, that the Hyprland it runs in is the one it was built for (the same commit, or another release of the same `0.x` line) and that the libraries it was built with are the ones in use. When they differ it pauses: it registers nothing, shows a notification, and `hyprctl plugin list` says `Paused (<code>)`. If the plugin is paused after a Hyprland update, rebuild it (`hyprpm update`), and restart Hyprland if the old one is still running.

Currently built for Hyprland 0.57.

## Contributing

Build, tests, internals and how releases are made: [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## License

BSD 3-Clause, see [LICENSE](LICENSE).
