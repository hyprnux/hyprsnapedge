# hyprsnapedge

A [Hyprland](https://hyprland.org/) plugin that tells you which screen-edge zone a dragged window is over, while it is dragged.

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

hyprpm installs the release of the plugin made for your Hyprland when it has one, and builds `main` otherwise.

### Manual build

```bash
git clone https://github.com/hyprnux/hyprsnapedge && cd hyprsnapedge
make
make check   # optional, needs no Hyprland
hyprctl plugin load $(pwd)/build/hyprsnapedge.so
```

Or persist it in your config:

```lua
hl.plugin.load("/path/to/hyprsnapedge.so")
```

Build requirements: `g++` with C++23, `make`, `pkg-config`, and the Hyprland development files (`hyprland`, `pixman`, `libdrm`), plus Lua's headers (`lua`).

## Interface

A Lua event, two Lua functions and an event on socket2:

```
Lua event  hyprsnapedge.zone(window, monitor, name)   the pointer's zone or monitor changed
Lua event  hyprsnapedge.drop(window, monitor, name)   the drag ended (sent a moment later, never inside the drag's own end)
Lua call   hl.plugin.hyprsnapedge.configure(band, corner)       thickness of the edge band and size of the corners, in pixels
Lua call   hl.plugin.hyprsnapedge.preview(monitor, x, y, w, h)  show the preview of a rectangle, in layout pixels
Lua call   hl.plugin.hyprsnapedge.preview_off()                 hide it
socket2    hyprsnapedge>>preview,MONITOR,X,Y,W,H   X and Y relative to that monitor
socket2    hyprsnapedge>>off                       also sent when the plugin unloads
```

`name` is one of `left right top tl tr bl br none`, a closed set: `top` is the maximized window, `tl tr bl br` are the corners and `none` is anywhere else, including the bottom edge away from the corners (a dock sits there). The defaults are a 16 pixel band along the edges and 96 pixel corners; `configure` changes them.

A drag opens at the first pointer movement after the previous one ended, once Hyprland's drag threshold is reached, and only for a floating window that is being moved. A resize, or a tiled window, opens no drag, and the plugin says nothing about it.

`preview` is accepted only while a drag is open and the pointer is in a zone, and only for the monitor the pointer is on: a Lua call cannot put a preview on screen that no drag asked for, nor leave one after the drag. The preview goes off by itself when the drag ends, when the window closes, when the monitor goes away and before a config reload.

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

A client of the event socket reads the same information without Lua:

```bash
socat -u UNIX-CONNECT:"$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.socket2.sock" - | grep '^hyprsnapedge>>'
```

A Lua config subscribes again after every reload: Hyprland builds a new Lua state each time, and the plugin keeps no reference to the old one.

## Never takes Hyprland down

Every listener and every Lua function runs its body in a `try`/`catch` and returns normally. An input it does not understand gives no zone and no preview. It holds weak pointers only, and nothing of Lua across a config reload. A window that closes, a monitor that goes away or a reload in the middle of a drag ends the drag and hides the preview. Each guard in `src/plugin.cpp` is commented with the failure it prevents.

The plugin makes no allocation, no I/O and no Lua call while the pointer moves inside one zone: it works only when the zone or the monitor changes.

## Which Hyprland it loads into

A Hyprland plugin is built against one Hyprland's headers. hyprsnapedge checks, when it loads, that the Hyprland it runs in is the one it was built for (the same commit, or another release of the same `0.x` line) and that the libraries it was built with are the ones in use. When they differ it pauses: it registers nothing, shows a notification, and `hyprctl plugin list` says `Paused (<code>)`. It is linked with `-z now`, so a function that its Hyprland no longer has fails the load, instead of killing Hyprland at the first call.

If the plugin is paused after a Hyprland update, rebuild it (`hyprpm update`), and restart Hyprland if the old one is still running.

## Layout

- `src/plugin.cpp`: the listeners, the drag state, the Lua functions and the socket2 events.
- `src/zone_band.hpp`: the zone names and the band test, plain integers and no Hyprland header.
- `src/hyprland_identity.hpp`: the rule that decides whether the build fits the running Hyprland.
- `tests/`: the identity rule and the band test, both `static_assert`s (building them checks them).

```bash
make BUILD=/some/dir          # the plugin
make BUILD=/some/dir check    # the tests
```

## License

BSD 3-Clause, see [LICENSE](LICENSE).
