local install = dofile("overlay/src/fullscreen_focus.lua")
local game = { pid = 41, address = "0x41", fullscreen = 2 }
local overlay = { pid = 42, address = "0x42" }
local sibling = { pid = 41, address = "0x43", fullscreen = 2 }
local current, hooks = game, {}
local options = { ["input.follow_mouse"] = 1, ["misc.mouse_move_focuses_monitor"] = true }
hl = {
    get_active_window = function() return current end,
    get_config = function(k) return options[k] end,
    config = function(c)
        for group, values in pairs(c) do
            for k, v in pairs(values) do options[group .. "." .. k] = v end
        end
    end,
    on = function(event, f)
        assert(not hooks[event])
        hooks[event] = f
        return { remove = function() hooks[event] = nil end }
    end,
}
local function start() install("test_focus", 41, 42, game.address, overlay.address) end
local function protected()
    assert(options["input.follow_mouse"] == 0 and not options["misc.mouse_move_focuses_monitor"])
end
local function restored()
    assert(options["input.follow_mouse"] == 1 and options["misc.mouse_move_focuses_monitor"])
end
local function stopped()
    restored()
    assert(not next(hooks) and not test_focus)
end

start()
start()
protected()
current = sibling
hooks["window.active"](current)
restored()
current = game
hooks["window.active"](game)
protected()
game.fullscreen = 0
hooks["window.fullscreen"](game)
restored()
game.fullscreen = 2
hooks["window.fullscreen"](game)
protected()
hooks["window.close"](sibling)
hooks["window.close"]({ pid = 42, address = "0x44" })
protected()
hooks["window.close"](overlay)
stopped()

-- Focus can change after the worker checks it but before Lua runs.
current = nil
start()
restored()
current = game
hooks["window.active"](game)
protected()
hooks["window.close"](game)
stopped()

start()
current = overlay
hooks["window.active"](overlay)
restored()
test_focus()
stopped()

current = game
start()
options["input.follow_mouse"] = 2
test_focus()
assert(options["input.follow_mouse"] == 2 and options["misc.mouse_move_focuses_monitor"])
start()
assert(not test_focus)
options["input.follow_mouse"] = 1
options["misc.mouse_move_focuses_monitor"] = false
start()
protected()
test_focus()
assert(options["input.follow_mouse"] == 1 and not options["misc.mouse_move_focuses_monitor"])
assert(not next(hooks) and not test_focus)
print("Fullscreen focus transitions, window close and custom settings passed")
