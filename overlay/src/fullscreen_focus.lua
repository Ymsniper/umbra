-- Called only after the worker verifies the fullscreen client and overlay.
return function(key, client_pid, overlay_pid, game_address, overlay_address)
    if _G[key] or hl.get_config("input.follow_mouse") ~= 1 then return end
    local hooks = {}
    -- nil means inactive. Both true and false are valid saved settings.
    local saved_monitor
    local function restore()
        if saved_monitor == nil then return end
        local config = {}
        if hl.get_config("input.follow_mouse") == 0 then
            config.input = { follow_mouse = 1 }
        end
        if saved_monitor and hl.get_config("misc.mouse_move_focuses_monitor") == false then
            config.misc = { mouse_move_focuses_monitor = true }
        end
        saved_monitor = nil
        if next(config) then hl.config(config) end
    end
    local function changed()
        local w = hl.get_active_window()
        if not w or w.pid ~= client_pid or w.address ~= game_address or w.fullscreen ~= 2 then
            restore()
            return
        end
        if saved_monitor ~= nil or hl.get_config("input.follow_mouse") ~= 1 then return end
        local monitor = hl.get_config("misc.mouse_move_focuses_monitor")
        if type(monitor) ~= "boolean" then return end
        saved_monitor = monitor
        hl.config({ input = { follow_mouse = 0 }, misc = { mouse_move_focuses_monitor = false } })
    end
    local function stop()
        if _G[key] ~= stop then return end
        _G[key] = nil
        for _, hook in ipairs(hooks) do hook:remove() end
        restore()
    end
    _G[key] = stop
    hooks[1] = hl.on("window.active", changed)
    hooks[2] = hl.on("window.fullscreen", changed)
    hooks[3] = hl.on("window.close", function(w)
        if w and ((w.pid == client_pid and w.address == game_address)
            or (w.pid == overlay_pid and w.address == overlay_address)) then
            stop()
        end
    end)
    changed()
end
