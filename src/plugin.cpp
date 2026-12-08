// hyprsnapedge: tells Lua and the event stream which snap zone a dragged window is over, so a
// shell can draw a preview of it before the button is released. It decides nothing about
// geometry: the zone names are a closed set (src/zone_band.hpp) and every rectangle comes from
// the Lua side, which reads the monitor's usable area when it is asked.
//
//   Lua event   hyprsnapedge.zone(window, monitor, name)   the pointer's zone or monitor changed
//   Lua event   hyprsnapedge.drop(window, monitor, name)   the drag ended (deferred: see onEnded)
//   Lua call    hl.plugin.hyprsnapedge.configure(band, corner)
//   Lua call    hl.plugin.hyprsnapedge.preview(monitor, x, y, w, h)   layout pixels
//   Lua call    hl.plugin.hyprsnapedge.preview_off()
//   socket2     hyprsnapedge>>preview,MONITOR,X,Y,W,H   X, Y relative to that monitor
//   socket2     hyprsnapedge>>off
//
// SAFETY comes first: the plugin must never take Hyprland down. Every listener and every Lua
// function runs its body in a try/catch and returns normally; an input it does not understand
// gives "no zone" or "no preview"; it keeps weak pointers only, and no reference to anything of
// Lua across a reload. Each guard below says the failure it prevents.
//
// Every Hyprland header call carries its place in the 0.57.2 headers (HL = /usr/include/hyprland/src).

#include "hyprland_identity.hpp"
#include "zone_band.hpp"

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/debug/log/Logger.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/helpers/Color.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/state/MonitorState.hpp>

#include <lua.hpp>

#include <cstdint>
#include <exception>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
    constexpr const char* NAME         = "hyprsnapedge";
    constexpr const char* LUA_NAMESPACE = "hyprsnapedge";
    constexpr const char* EVENT_ZONE    = "hyprsnapedge.zone";
    constexpr const char* EVENT_DROP    = "hyprsnapedge.drop";
    constexpr const char* STREAM_EVENT  = "hyprsnapedge";

    // Shown by `hyprctl plugin list`; the Makefile passes it (a release tag, or "dev").
#ifndef HYPRSNAPEDGE_VERSION
#define HYPRSNAPEDGE_VERSION "dev"
#endif
    constexpr const char* VERSION = HYPRSNAPEDGE_VERSION;

    // A caught error is logged, never more than this many times per load: a fault that repeats on
    // every pointer move must not fill the log.
    constexpr int MAX_LOGGED = 20;

    // HL/event/EventBus.hpp:61: the type a plugin event is made of.
    using CCustomEvent = Event::CEventBus::CCustomEvent;

    HANDLE g_handle = nullptr;

    // True only once PLUGIN_INIT found this copy fit for the running Hyprland and registered
    // everything. A paused copy registered nothing, so PLUGIN_EXIT has nothing to undo. Every
    // callback below starts with it: a callback that runs after PLUGIN_EXIT began does nothing.
    bool g_active = false;

    // Raised when what a deferred callback captured can no longer be trusted (a reload, the exit).
    uint64_t g_generation = 0;
    int      g_logged     = 0;

    ZoneBand::SBands g_bands = ZoneBand::DEFAULT_BANDS;

    std::vector<CHyprSignalListener> g_listeners;
    SP<CCustomEvent>                 g_zoneEvent;
    SP<CCustomEvent>                 g_dropEvent;

    // HL/managers/eventLoop/EventLoopManager.hpp:68: the lock cancels its callback when it is
    // destroyed, so PLUGIN_EXIT can take the pending drop out before the library is unmapped (a
    // plain doLater would call into code that is gone).
    UP<SEventLoopDoLaterLock> g_pendingDrop;

    // The one drag the plugin follows. Plain data and weak pointers: nothing here keeps a window,
    // a monitor or a layout target alive, and nothing of Lua.
    struct SDrag {
        bool                open = false;
        WP<Layout::ITarget> target;  // expires when the window goes
        PHLWINDOWREF        window;
        PHLMONITORREF       monitor; // the monitor of the last zone event; empty = none
        ZoneBand::EZone     zone = ZoneBand::EZone::None;

        // The preview the shell was told to draw, for which zone, and the exact line (to say
        // nothing twice).
        bool            previewShown = false;
        ZoneBand::EZone previewZone  = ZoneBand::EZone::None;
        std::string     previewData;
    };

    SDrag g_drag;

    void notify(const std::string& text, const CHyprColor& color) {
        // HL/plugins/PluginAPI.hpp:232. Not the V2: V2 passes Hyprland's types inside std::any,
        // and a copy built for another Hyprland (the pause) must not touch them.
        HyprlandAPI::addNotification(g_handle, std::format("[{}] {}", NAME, text), color, 10000);
    }

    // One log line for an error that was caught and ignored (HL/debug/log/Logger.hpp:40, :69).
    // It never throws and never logs more than MAX_LOGGED lines.
    void caught(const char* where, const char* what) noexcept {
        try {
            if (g_logged >= MAX_LOGGED || !Log::logger)
                return;
            ++g_logged;
            Log::logger->log(Log::ERR, std::format("[{}] {}: ignored an error: {}", NAME, where, what));
        } catch (...) {
        }
    }

    // A line of the event stream (HL/ipc/s2/S2.hpp:12-15, :20, :26). The only thing the plugin sends
    // outside Hyprland; the data never holds more than the checked monitor name and integers.
    void post(std::string data) {
        const auto& socket = IPC::Socket2::sock();
        if (!socket)
            return; // Hyprland is shutting down
        socket->postEvent(IPC::Socket2::SEvent{.event = STREAM_EVENT, .data = std::move(data)});
    }

    // Tells the shell no preview is on. `always`: also when none is known to be (the drag ended,
    // the plugin goes): a shell that missed a line is told again.
    void endPreview(bool always) {
        if (!always && !g_drag.previewShown)
            return;
        g_drag.previewShown = false;
        g_drag.previewZone  = ZoneBand::EZone::None;
        g_drag.previewData.clear();
        post("off");
    }

    // Forgets the drag and takes the preview down. Never throws: it runs after an error.
    void abortDrag() noexcept {
        try {
            endPreview(g_drag.open);
        } catch (...) {
        }
        try {
            g_drag = SDrag{};
        } catch (...) {
        }
    }

    // The plugin's Lua event, run synchronously by Hyprland in the caller's frame (HL/event/
    // EventBus.hpp:81). The window and monitor go as weak references, the name as a string:
    // nothing is kept by Lua or by the event.
    void emitEvent(const SP<CCustomEvent>& event, const PHLWINDOWREF& window, const PHLMONITORREF& monitor, ZoneBand::EZone zone) {
        if (!event)
            return;
        const auto result = event->emit(std::vector<CCustomEvent::ValidVariant>{window, monitor, std::string(ZoneBand::name(zone))});
        if (!result)
            caught("emit", result.error().c_str());
    }

    // The pointer moved, or the monitor changed: finds the zone under it and, only if the zone or
    // the monitor differs from the last time, tells Lua. Nothing is allocated unless it differs.
    void followPointer() {
        // HL/managers/input/InputManager.hpp:345 (the global) and :141. Null before Hyprland has
        // built it.
        if (!g_pInputManager)
            return;
        const Vector2D pointer = g_pInputManager->getMouseCoordsInternal();
        // A NaN or an infinity is no position: keep the last zone rather than guess one.
        if (!ZoneBand::sane(pointer.x) || !ZoneBand::sane(pointer.y))
            return;
        const int px = ZoneBand::floorInt(pointer.x), py = ZoneBand::floorInt(pointer.y);

        // HL/state/MonitorState.hpp:46 (the accessor) and :20 (monitors()).
        const auto& monitors = State::monitorState();
        if (!monitors)
            return;

        // The zone of the monitor the pointer is in. A monitor is found by its box, not by the focus:
        // no accessor of "the monitor at this point" was read in the headers.
        ZoneBand::EZone      zone = ZoneBand::EZone::None;
        const PHLMONITOR*    hit  = nullptr;
        for (const auto& monitor : monitors->monitors()) {
            // Null: a monitor being removed can leave a hole; a disabled one has no box to test.
            if (!monitor || !monitor->enabled()) // HL/output/Monitor.hpp:309
                continue;
            const CBox box  = monitor->logicalBox(); // HL/output/Monitor.hpp:305
            const auto area = ZoneBand::boxOf(box.x, box.y, box.w, box.h);
            if (!area || px < area->x || py < area->y || px >= area->x + area->w || py >= area->y + area->h)
                continue;
            hit  = &monitor;
            zone = ZoneBand::classify(px - area->x, py - area->y, area->w, area->h, g_bands);
            break;
        }

        const bool sameMonitor = hit ? (g_drag.monitor == *hit) : !g_drag.monitor.valid();
        if (sameMonitor && zone == g_drag.zone)
            return;

        // State first, then the event: the Lua handler answers with preview(), which reads it.
        g_drag.zone = zone;
        if (hit)
            g_drag.monitor = *hit;
        else
            g_drag.monitor.reset();

        // The pointer is in no monitor (a gap of the layout): nothing for Lua to compute on, and no
        // monitor to give it. The preview goes off here, without asking.
        if (!hit) {
            endPreview(false);
            return;
        }

        emitEvent(g_zoneEvent, g_drag.window, g_drag.monitor, zone);

        // Lua answers a zone change with preview() or preview_off(). If it did not (an error in its
        // handler, no handler), the preview of the old zone must not stay on screen: the state is
        // read again, as the handler may have ended the drag.
        if (g_drag.open && g_drag.previewShown && g_drag.previewZone != g_drag.zone)
            endPreview(false);
    }

    void onMotion() {
        if (!g_active)
            return;
        // HL/layout/LayoutManager.hpp:111 and :104. Null checks: the controller is Hyprland's, and
        // this runs on every pointer move.
        if (!g_layoutManager)
            return;
        const auto& controller = g_layoutManager->dragController();
        if (!controller)
            return;

        if (g_drag.open) {
            // The window was destroyed, or the drag is no longer a move: stop following it.
            if (g_drag.target.expired() || controller->mode() != MBIND_MOVE) { // HL/layout/supplementary/DragController.hpp:26
                abortDrag();
                return;
            }
            followPointer();
            return;
        }

        // Opens a drag at the first motion after an ended, once the controller says the threshold was
        // reached (HL/layout/supplementary/DragController.hpp:28 and :30, mode and threshold first: the
        // cheapest refusal). MBIND_MOVE: HL/managers/input/InputManager.hpp:40.
        if (controller->mode() != MBIND_MOVE || !controller->dragThresholdReached() || controller->draggingTiled())
            return;
        const auto target = controller->target(); // :40; null when no window is held
        if (!target || !target->floating())      // HL/layout/target/Target.hpp:66: a tiled window never snaps
            return;
        const auto window = target->window();     // HL/layout/target/Target.hpp:52
        if (!window)
            return;

        g_drag        = SDrag{};
        g_drag.open   = true;
        g_drag.target = target;
        g_drag.window = window;
        followPointer();
    }

    // The drag ended. The preview goes off at once, here; the drop goes to Lua one idle turn later.
    // Why deferred: this runs inside the controller's own dragEnd(), whose state may not be reset
    // yet (not proved from the headers), and a snap placed from here would move the window the
    // controller is still holding. A Lua handler that snaps the window listens to the drop.
    void onEnded() {
        if (!g_active || !g_drag.open)
            return;
        const PHLWINDOWREF  window  = g_drag.window;
        const PHLMONITORREF monitor = g_drag.monitor;
        const auto          zone    = g_drag.zone;

        endPreview(true);
        g_drag = SDrag{};

        // No monitor = the button was released outside every screen: nothing to hand to Lua.
        if (!g_dropEvent || !monitor.valid() || !g_pEventLoopManager)
            return;
        const uint64_t generation = g_generation;
        g_pendingDrop             = g_pEventLoopManager->doLaterLock([window, monitor, zone, generation] {
            try {
                // A reload or the exit came in between, or the window or the monitor is gone.
                if (!g_active || generation != g_generation || window.expired() || monitor.expired())
                    return;
                emitEvent(g_dropEvent, window, monitor, zone);
            } catch (const std::exception& e) {
                caught("drop", e.what());
            } catch (...) {
                caught("drop", "unknown");
            }
        });
    }

    // A monitor is going: if it is the one the pointer was on, the zone there is no more. Lua is not
    // told (its monitor object is about to be invalid); the preview just goes off.
    void onMonitorGone(const PHLMONITOR& monitor) {
        if (!g_active || !g_drag.open || !monitor || !(g_drag.monitor == monitor))
            return;
        endPreview(false);
        g_drag.zone    = ZoneBand::EZone::None;
        g_drag.monitor = PHLMONITORREF{};
    }

    // The window being dragged closes: stop following it.
    void onWindowClose(const PHLWINDOW& window) {
        if (!g_active || !g_drag.open || !window || !(g_drag.window == window))
            return;
        abortDrag();
    }

    // True from the moment the config starts to be read again until the new Lua state has been told
    // about the two events again (onReloaded).
    bool g_eventsStale = false;

    // The config is about to be read again: Lua's state is going and a new one comes. Nothing of the
    // old one is held, but a drag in progress is forgotten (the next motion opens it again against
    // the new Lua state) and a drop still waiting is cancelled. The new state will not know the
    // events (onReloaded).
    void onPreReload() {
        if (!g_active)
            return;
        ++g_generation;
        g_eventsStale = true;
        g_pendingDrop.reset();
        abortDrag();
    }

    // The config has been read again, into the new Lua state (HL/event/EventBus.hpp:205, sent at the
    // end of the reload). Hyprland tells its Lua side about a plugin's event once, when the plugin
    // adds it (pluginEventAdded, HL/event/EventBus.hpp:213, sent by addEvent). Each reload builds a
    // new Lua event handler that never asks the bus for the events that already exist: without this,
    // hl.on("hyprsnapedge.zone", ...) is accepted in the new state and nothing ever reaches it. The
    // same signal is sent again for each of the two events, which the new handler takes up. Only
    // after a reload this plugin saw begin: a plugin loaded while the config is being read added
    // its events into the new handler already, and must not add them twice.
    void onReloaded() {
        if (!g_active || !g_eventsStale)
            return;
        g_eventsStale = false;
        const auto& bus = Event::bus(); // HL/event/EventBus.hpp:223
        if (!bus)
            return;
        if (g_zoneEvent)
            bus->m_events.pluginEventAdded.emit(g_zoneEvent);
        if (g_dropEvent)
            bus->m_events.pluginEventAdded.emit(g_dropEvent);
    }

    // A listener body in a try/catch with one log line, whatever it throws (Hyprland's own
    // exception handling is not ours to rely on: a plugin's throw would leave its frame).
    template <typename Fn>
    void guarded(const char* where, Fn&& fn) noexcept {
        try {
            fn();
        } catch (const std::exception& e) {
            caught(where, e.what());
            abortDrag();
        } catch (...) {
            caught(where, "unknown");
            abortDrag();
        }
    }

    // ── what Lua may call ────────────────────────────────────────────────────────────────────
    // Never lua_error, never luaL_check*: they longjmp out of this frame over C++ objects. Only
    // type-tested reads, an answer pushed as a boolean, and a normal return, whatever came in.

    // The number at index `i`, only if it is one (a string "5" is refused: lua_type does not convert).
    std::optional<double> luaNumber(lua_State* L, int i) {
        if (lua_type(L, i) != LUA_TNUMBER)
            return std::nullopt;
        int          isNumber = 0;
        const double v        = lua_tonumberx(L, i, &isNumber);
        return isNumber ? std::optional<double>{v} : std::nullopt;
    }

    // The string at index `i`, only if it is one and no longer than a monitor's name may be.
    std::optional<std::string_view> luaText(lua_State* L, int i) {
        if (lua_type(L, i) != LUA_TSTRING)
            return std::nullopt;
        size_t      length = 0;
        const char* text   = lua_tolstring(L, i, &length);
        if (!text || length > 64)
            return std::nullopt;
        return std::string_view{text, length};
    }

    // hl.plugin.hyprsnapedge.configure(band, corner): the thickness of the edge band and the size of
    // the corner zones, from the Lua side. true when taken.
    int luaConfigure(lua_State* L) {
        bool taken = false;
        try {
            const auto band = luaNumber(L, 1), corner = luaNumber(L, 2);
            if (g_active && band && corner) {
                if (const auto bands = ZoneBand::bands(*band, *corner)) {
                    g_bands = *bands;
                    taken   = true;
                }
            }
        } catch (const std::exception& e) {
            caught("configure", e.what());
        } catch (...) {
            caught("configure", "unknown");
        }
        lua_pushboolean(L, taken);
        return 1;
    }

    // Shows the preview of the current zone: `monitorName` must name the monitor the pointer is on,
    // and the rectangle (layout pixels, from the Lua side) must lie within it. Returns whether it is
    // shown; on false the caller turns the preview off.
    bool showPreview(std::string_view monitorName, double x, double y, double w, double h) {
        // Only during a drag, and only for a zone the plugin itself named: Lua cannot put a
        // preview on screen that no drag asked for, nor leave one after the drag.
        if (!g_active || !g_drag.open || g_drag.zone == ZoneBand::EZone::None)
            return false;
        if (!ZoneBand::plausibleName(monitorName))
            return false;
        const auto& monitors = State::monitorState();
        if (!monitors)
            return false;
        for (const auto& monitor : monitors->monitors()) {
            if (!monitor || monitor->name() != monitorName) // HL/output/Monitor.hpp:295
                continue;
            if (!(g_drag.monitor == monitor))
                return false;
            const CBox box  = monitor->logicalBox();
            const auto area = ZoneBand::boxOf(box.x, box.y, box.w, box.h);
            if (!area)
                return false;
            const auto local = ZoneBand::localRect(x, y, w, h, *area);
            if (!local)
                return false;
            std::string data = std::format("preview,{},{},{},{},{}", monitorName, local->x, local->y, local->w, local->h);
            if (g_drag.previewShown && g_drag.previewData == data)
                return true;
            post(data);
            g_drag.previewShown = true;
            g_drag.previewZone  = g_drag.zone;
            g_drag.previewData  = std::move(data);
            return true;
        }
        return false;
    }

    // hl.plugin.hyprsnapedge.preview(monitor, x, y, w, h): true when the preview is on.
    int luaPreview(lua_State* L) {
        bool shown = false;
        try {
            const auto name = luaText(L, 1);
            const auto x = luaNumber(L, 2), y = luaNumber(L, 3), w = luaNumber(L, 4), h = luaNumber(L, 5);
            shown = name && x && y && w && h && showPreview(*name, *x, *y, *w, *h);
            if (!shown)
                endPreview(false); // an input that is not understood is "no preview"
        } catch (const std::exception& e) {
            caught("preview", e.what());
            abortDrag();
        } catch (...) {
            caught("preview", "unknown");
            abortDrag();
        }
        lua_pushboolean(L, shown);
        return 1;
    }

    // hl.plugin.hyprsnapedge.preview_off(): true.
    int luaPreviewOff(lua_State* L) {
        try {
            endPreview(false);
        } catch (const std::exception& e) {
            caught("preview_off", e.what());
        } catch (...) {
            caught("preview_off", "unknown");
        }
        lua_pushboolean(L, 1);
        return 1;
    }

    // ── load and unload ──────────────────────────────────────────────────────────────────────

    // Everything PLUGIN_INIT registered, undone. Safe to call twice and after a half-done init.
    void teardown() noexcept {
        try {
            ++g_generation;
            // First the inputs: no listener, no drop waiting. A listener that is gone cannot be
            // called into unmapped code.
            g_pendingDrop.reset();
            g_listeners.clear();
            // Then the shell is told no preview is on, whatever it last heard.
            try {
                post("off");
            } catch (...) {
            }
            if (g_handle) {
                HyprlandAPI::removeLuaFunction(g_handle, LUA_NAMESPACE, "configure");
                HyprlandAPI::removeLuaFunction(g_handle, LUA_NAMESPACE, "preview");
                HyprlandAPI::removeLuaFunction(g_handle, LUA_NAMESPACE, "preview_off");
                if (g_zoneEvent)
                    HyprlandAPI::removeEvent(g_handle, EVENT_ZONE);
                if (g_dropEvent)
                    HyprlandAPI::removeEvent(g_handle, EVENT_DROP);
            }
            g_zoneEvent.reset();
            g_dropEvent.reset();
            g_drag = SDrag{};
        } catch (...) {
        }
    }

    // Registers the events, the Lua functions and the listeners. May throw: PLUGIN_INIT catches.
    void registerAll() {
        const auto& bus = Event::bus(); // HL/event/EventBus.hpp:223
        if (!bus)
            throw std::runtime_error("no event bus");
        if (!g_layoutManager || !g_layoutManager->dragController())
            throw std::runtime_error("no drag controller");

        // The two events; Lua subscribes with hl.on("hyprsnapedge.zone", ...) once the plugin is
        // loaded (HL/plugins/PluginAPI.hpp:373, types HL/event/EventBus.hpp:65-73).
        using EType = CCustomEvent::eType;
        g_zoneEvent = makeShared<CCustomEvent>(EVENT_ZONE, std::vector<EType>{CCustomEvent::TYPE_WINDOW, CCustomEvent::TYPE_MONITOR, CCustomEvent::TYPE_STRING});
        g_dropEvent = makeShared<CCustomEvent>(EVENT_DROP, std::vector<EType>{CCustomEvent::TYPE_WINDOW, CCustomEvent::TYPE_MONITOR, CCustomEvent::TYPE_STRING});
        if (!HyprlandAPI::addEvent(g_handle, g_zoneEvent)) {
            g_zoneEvent.reset();
            notify(std::format("the event {} was refused: no zone reaches Lua", EVENT_ZONE), CHyprColor{1.0, 0.8, 0.2, 1.0});
        }
        if (!HyprlandAPI::addEvent(g_handle, g_dropEvent))
            g_dropEvent.reset();

        // HL/plugins/PluginAPI.hpp:359: appear as hl.plugin.hyprsnapedge.<name>, removed on unload.
        const bool functions = HyprlandAPI::addLuaFunction(g_handle, LUA_NAMESPACE, "configure", luaConfigure) &&
            HyprlandAPI::addLuaFunction(g_handle, LUA_NAMESPACE, "preview", luaPreview) && HyprlandAPI::addLuaFunction(g_handle, LUA_NAMESPACE, "preview_off", luaPreviewOff);
        if (!functions)
            throw std::runtime_error("the Lua functions were refused");

        // The drag controller's two signals, neither cancellable: the plugin blocks nothing
        // (HL/layout/supplementary/DragController.hpp:43-44, listen: hyprutils/signal/Signal.hpp:48).
        const auto& controller = g_layoutManager->dragController();
        g_listeners.push_back(controller->m_events.motion.listen([] { guarded("motion", onMotion); }));
        g_listeners.push_back(controller->m_events.ended.listen([] { guarded("ended", onEnded); }));
        // A monitor unplugged, a window closed, a reload begun and ended: HL/event/EventBus.hpp:185-186,
        // :100, :204-205.
        g_listeners.push_back(bus->m_events.monitor.preRemoved.listen([](PHLMONITOR m) { guarded("monitor", [&] { onMonitorGone(m); }); }));
        g_listeners.push_back(bus->m_events.monitor.removed.listen([](PHLMONITOR m) { guarded("monitor", [&] { onMonitorGone(m); }); }));
        g_listeners.push_back(bus->m_events.window.close.listen([](PHLWINDOW w) { guarded("close", [&] { onWindowClose(w); }); }));
        g_listeners.push_back(bus->m_events.config.preReload.listen([] { guarded("reload", onPreReload); }));
        g_listeners.push_back(bus->m_events.config.reloaded.listen([] { guarded("reloaded", onReloaded); }));
    }

    struct SPause {
        const char* code;    // a short word: what `hyprctl plugin list` shows
        std::string message; // "built for Hyprland 0.56, running 0.57"
    };

    // Why this copy must not run in the running Hyprland, or nothing when it may. A plugin only
    // works in the Hyprland and with the libraries it was built with: a copy built for another
    // one reads structures that are no longer where it expects. Calls only what Hyprland keeps
    // the same across versions (getHyprlandVersion and the two hash functions), so it is safe in
    // a copy built for another Hyprland. The same rule as hyprglass's.
    std::optional<SPause> pauseReason(HANDLE handle) {
        const SVersionInfo running = HyprlandAPI::getHyprlandVersion(handle);
        if (HyprlandIdentity::compare(GIT_TAG, GIT_COMMIT_HASH, running.tag, running.hash) == HyprlandIdentity::EVerdict::Mismatch)
            return SPause{"hyprland_version", std::format("built for Hyprland {}, running {}", HyprlandIdentity::describe(GIT_TAG, GIT_COMMIT_HASH),
                                                          HyprlandIdentity::describe(running.tag, running.hash))};

        // __hyprland_api_get_hash() is Hyprland's, _get_client_hash() the one compiled into this plugin.
        const std::string_view runningLibraries = HyprlandIdentity::dependencySuffix(__hyprland_api_get_hash());
        const std::string_view builtLibraries   = HyprlandIdentity::dependencySuffix(__hyprland_api_get_client_hash());
        if (runningLibraries != builtLibraries) {
            const auto difference = HyprlandIdentity::dependencyDifferences(builtLibraries, runningLibraries);
            return SPause{"dependencies", std::format("built with {}", difference.empty() ? std::string("other Hyprland libraries") : difference)};
        }
        return std::nullopt;
    }
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    g_handle      = handle;
    g_logged      = 0;
    g_eventsStale = false;
    g_bands       = ZoneBand::DEFAULT_BANDS;

    // Before anything is registered. A copy that does not fit pauses: it says why, returns
    // normally (never a throw), and stays loaded and inert until Hyprland unloads it.
    // addNotification, not V2: V2 passes Hyprland's types inside std::any, and this Hyprland is
    // not the one they were built for.
    try {
        if (const auto pause = pauseReason(handle)) {
            HyprlandAPI::addNotification(handle, std::format("[{}] Paused: {}", NAME, pause->message), CHyprColor{1.0, 0.8, 0.2, 1.0}, 10000);
            return {NAME, std::format("Paused ({}): {}", pause->code, pause->message), "Hyprnux", VERSION};
        }
    } catch (...) {
        return {NAME, "Paused (init_failed): the version check failed", "Hyprnux", VERSION};
    }

    // PLUGIN_INIT never throws: a half registered plugin is undone and paused instead.
    try {
        g_active = true;
        registerAll();
    } catch (const std::exception& e) {
        g_active = false;
        teardown();
        caught("init", e.what());
        return {NAME, std::format("Paused (init_failed): {}", e.what()), "Hyprnux", VERSION};
    } catch (...) {
        g_active = false;
        teardown();
        return {NAME, "Paused (init_failed): unknown error", "Hyprnux", VERSION};
    }

    return {NAME, "Names the snap zone a dragged window is over, so a shell can preview it", "Hyprnux", VERSION};
}

APICALL EXPORT void PLUGIN_EXIT() {
    // A paused copy registered nothing.
    if (!g_active)
        return;
    g_active = false;
    // Listeners, the pending drop and the Lua functions first, then "off" for the shell. Hyprland
    // unloads plugins before it destroys socket2, also at exit.
    teardown();
}
