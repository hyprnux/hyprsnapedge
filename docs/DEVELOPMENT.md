# Developing hyprsnapedge

How the plugin works inside, how to build and test it, and how it is released. For what it does and how to use it, see the [README](../README.md).

## Layout

- `src/plugin.cpp`: the listeners, the drag state, the Lua functions and the socket2 events.
- `src/zone_band.hpp`: the zone names and the band test, plain integers and no Hyprland header.
- `src/hyprland_identity.hpp`: the rule that decides whether the build fits the running Hyprland.
- `tests/`: the identity rule and the band test, both `static_assert`s (building them checks them).
- `.github/workflows/`: the pipelines (see [Pipelines](#pipelines)).
- `.chglog/`, `.commitlintrc.yml`: the changelog template and the commit message rules.

## How it works

### Drag

The plugin listens to the two signals of Hyprland's drag controller (`motion` and `ended`). Neither is cancellable: the plugin blocks nothing.

A drag opens at the first pointer movement after the previous one ended, once Hyprland's drag threshold is reached (the controller's `dragThresholdReached()`), and only for a floating window that is being moved (`MBIND_MOVE`). A resize, or a tiled window, opens no drag, and the plugin says nothing about it. Hyprland's own threshold is used: the plugin has no setting for it.

While a drag is open, each pointer movement is tested against the bands of the monitor under the pointer (`src/zone_band.hpp`). The plugin makes no allocation, no I/O and no Lua call while the pointer moves inside one zone: it works only when the zone or the monitor changes. Then it sends the `hyprsnapedge.zone` Lua event, and the Lua side answers with `preview` or `preview_off`.

### End of the drag

When the drag ends, the preview goes off at once. The `hyprsnapedge.drop` event goes to Lua one idle turn later, not inside the controller's own `dragEnd()`: its state may not be reset yet, and a snap placed from there would move the window the controller is still holding. A Lua handler that snaps the window listens to `drop`. A release outside every screen sends no drop.

The pending drop is held by a lock that cancels it when destroyed, so unloading the plugin takes it out before the library is unmapped.

### Preview

`preview` is accepted only while a drag is open and the pointer is in a zone, and only for the monitor the pointer is on. The preview is a line on Hyprland's event socket (`hyprsnapedge>>preview,MONITOR,X,Y,W,H`, then `hyprsnapedge>>off`); the plugin draws nothing itself. The line holds only the checked monitor name and integers.

### Config reload

Hyprland builds a new Lua state at every config reload. The plugin keeps no reference to anything of the old one, and it reannounces its events to the new one:

1. Before the reload (`config.preReload`), a drag in progress is forgotten (the next movement opens it again against the new Lua state), a pending drop is cancelled, the preview goes off, and the plugin notes that its two events are stale.
2. After the reload (`config.reloaded`), Hyprland has read the config into the new Lua state. Hyprland tells its Lua side about a plugin's event once, when the plugin adds it (`pluginEventAdded`, sent by `addEvent`); a new Lua event handler never asks the bus for the events that already exist. Without a second announcement, `hl.on("hyprsnapedge.zone", ...)` is accepted in the new state and nothing ever reaches it. So the plugin emits `pluginEventAdded` again for each of its two events, and the new handler takes them up.

This happens only after a reload the plugin saw begin: a plugin loaded while the config is being read added its events into the new handler already, and must not add them twice.

The config subscribes again by itself, since reading it runs its `hl.on` calls again in the new state.

### Never takes Hyprland down

Every listener and every Lua function runs its body in a `try`/`catch` and returns normally. An input it does not understand gives no zone and no preview. The plugin holds weak pointers only, and nothing of Lua across a config reload. A window that closes, a monitor that goes away or a reload in the middle of a drag ends the drag and hides the preview. Each guard in `src/plugin.cpp` is commented with the failure it prevents. A caught error is logged at most 20 times per load, so a fault that repeats on every pointer move cannot fill the log.

### Which Hyprland it loads into

At load, before anything is registered, the plugin compares the Hyprland headers it was built against with the Hyprland it runs in (`src/hyprland_identity.hpp`): the same commit, or another release of the same `0.x` line, and the same libraries (aquamarine, hypr*). When they differ it pauses: it registers nothing, shows a notification, returns normally (never a throw) and stays loaded and inert until Hyprland unloads it. It is linked with `-z now`, so a function that its Hyprland no longer has fails the load, instead of killing Hyprland at the first call. The plugin also uses `addNotification` rather than its V2, because V2 passes Hyprland's types inside `std::any` and a paused copy must not touch them.

### References into Hyprland's headers

Every call into Hyprland carries its place in the 0.57.2 headers in a comment (`HL` is `/usr/include/hyprland/src`). The ones that matter, to check again at each Hyprland release:

| Header | What the plugin uses |
|---|---|
| `HL/event/EventBus.hpp` | `:61` the type of a plugin event, `:65-73` its argument types, `:81` how Lua runs it, `:100` `window.close`, `:185-186` `monitor.preRemoved` and `removed`, `:204` `config.preReload`, `:205` `config.reloaded`, `:213` `pluginEventAdded`, `:223` `Event::bus()` |
| `HL/layout/supplementary/DragController.hpp` | `:26` the mode, `:28` and `:30` the threshold, `:40` the target, `:43-44` the `motion` and `ended` signals |
| `HL/layout/LayoutManager.hpp` | `:104` and `:111`, the way to the drag controller |
| `HL/layout/target/Target.hpp` | `:52` the window, `:66` floating |
| `HL/managers/input/InputManager.hpp` | `:40` `MBIND_MOVE`, `:141` and `:345` the pointer position and the global |
| `HL/managers/eventLoop/EventLoopManager.hpp` | `:68` the do-later lock |
| `HL/plugins/PluginAPI.hpp` | `:232` notifications, `:359` Lua functions, `:373` events |
| `HL/ipc/s2/S2.hpp` | `:12-15`, `:20`, `:26` the event stream |
| `HL/state/MonitorState.hpp`, `HL/output/Monitor.hpp` | the monitors, their boxes and names |

Line numbers move between Hyprland releases; the comments in `src/plugin.cpp` are the reference.

## Building

Requirements: `g++` with C++23, `make`, `pkg-config`, and the Hyprland development files (`hyprland`, `pixman`, `libdrm`), plus Lua's headers (`lua`).

```bash
git clone https://github.com/hyprnux/hyprsnapedge && cd hyprsnapedge
git checkout hyprland-0.57   # the branch of your Hyprland version; main is the development branch
make
make check                   # the tests, no Hyprland needed
hyprctl plugin load $(pwd)/build/hyprsnapedge.so
```

Everything is built under `$(BUILD)`, never next to the sources:

```bash
make BUILD=/some/dir          # the plugin
make BUILD=/some/dir check    # the tests
make clean
```

The version shown by `hyprctl plugin list` comes from `HYPRSNAPEDGE_VERSION`: a release build passes it, other builds use `git describe` of their own checkout, or `dev`. Changing it needs `make clean`. A packager can pass `PREFIX_MAP` (`-ffile-prefix-map` options) so the debug info does not keep the build machine's paths.

The Makefile adds `--no-gnu-unique` for `g++`: without it the library is never really unloaded, and a reload would keep the old code.

## Testing

The identity rule and the zone band rules are `constexpr`, checked by `static_assert`: building a test is running it. `make check` needs no Hyprland and no display.

What needs a running Hyprland (the listeners, the Lua events, the socket2 lines) is tried by loading `build/hyprsnapedge.so` into a throwaway Hyprland session and dragging a floating window:

```bash
hyprctl plugin unload $(pwd)/build/hyprsnapedge.so   # when a previous build is loaded
make && hyprctl plugin load $(pwd)/build/hyprsnapedge.so
socat -u UNIX-CONNECT:"$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.socket2.sock" - | grep '^hyprsnapedge>>'
```

After a change that touches the reload behaviour, reload the config (`hyprctl reload`) and drag again: the Lua event must still arrive.

## Branches and commits

| Branch | Holds | Target it for |
|---|---|---|
| `main` | development | fixes and features |
| `hyprland-X.Y` (e.g. `hyprland-0.57`) | the plugin as built for the Hyprland X.Y release | what a release of that line is made from |

`main` is where the plugin is developed. When Hyprland releases a new minor version (X.Y.0), the maintainer cuts `hyprland-X.Y` from `main`. A change for a released line reaches its branch through a pull request that the maintainer merges.

Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/), checked by commitlint (`.commitlintrc.yml`) on every pull request. The release notes and the changelog are made from them.

## Pipelines

No workflow ever commits, merges, tags or pushes to a branch of the repository. A workflow may open a pull request or an issue, and publish a release; the maintainer merges, tags and pushes.

- **CI** (`ci.yml`): on pull requests into `main` and `hyprland-*`, on a nightly schedule and on demand. It checks the commit messages (pull requests), builds the plugin and runs `make check`, in an Arch Linux container with Arch's Hyprland. It warns when Arch ships another Hyprland than the one named in `.hyprland-version`.
- **Check Hyprland Updates** (`hyprland-update.yml`): every day, it reads the latest Hyprland release. For a new point release of a line that has its `hyprland-X.Y` branch, it opens a pull request on that branch that sets `.hyprland-version`. For a new minor release without a branch, it opens an issue asking for the branch to be cut from `main`.
- **Release** (`release.yml`): when a tag `vX.Y.Z` is pushed. It checks the tag, builds, and creates the GitHub release with its notes, `hyprsnapedge.so` and the changelog.

## Releasing

All steps are the maintainer's, from a checkout:

1. On the stable branch of the Hyprland line (`hyprland-X.Y`), make sure `.hyprland-version` names the Hyprland release that Arch ships and the plugin builds against.
2. Write the section of the new version at the top of `CHANGELOG.md`, in the format already there (`## vX.Y.Z - YYYY-MM-DD`, then `### Bug Fixes`, `### Features`, ... with one `* ` line each). `git-chglog --config .chglog/config.yml` drafts it from the commits.
3. Commit it, and tag that commit `vX.Y.Z` on the stable branch.
4. Push the branch and the tag. The Release workflow starts from the tag. It refuses to release when the tag is not `vX.Y.Z`, when its commit is on no `hyprland-*` branch, when `CHANGELOG.md` has no section for that version, when Arch's Hyprland is not the one in `.hyprland-version`, or when the Hyprland headers carry no release tag (the binary could not tell which Hyprland it was built for).
5. Pin the release for hyprpm, in a signed commit on `main`, once the release exists: hyprpm clones the default branch, reads `hyprpm.toml` there, finds the pin that matches the running Hyprland's commit and resets the clone to the paired commit before building. Add the pair to `commit_pins`:

   ```toml
   commit_pins = [
     ["<Hyprland release commit>", "<hyprsnapedge release commit>"], # hyprland X.Y.Z -> hyprsnapedge vA.B.C
   ]
   ```

   A pin names a commit that already exists, so it is added by the commit that follows the tagged one, never by the tagged commit itself. Every Hyprland release that has a plugin release must stay pinned: without a matching pin hyprpm builds `main`, which is not made for that Hyprland.

   The tagged commit lives on the stable branch, not on `main`: that is enough, since the clone holds every branch and hyprpm resets it to the commit by its hash.
