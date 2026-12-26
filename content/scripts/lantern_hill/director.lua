-- director.lua: the rules of the game. Counts lanterns, saves, handles wisps, the pause menu,
-- the HUD and the ending.
properties = {
    slot = "lantern_hill",  -- save slot name
    total = 5,              -- lanterns in the level
}

local SOUNDS = "samples_game/lantern_hill/sounds/"
local TITLE = "scenes/lantern_hill/title.aescene"
local LEVEL = "scenes/lantern_hill/hill.aescene"
local GOLD = { 1.0, 0.78, 0.35 }
local DIM = { 0.78, 0.76, 0.85 }

local function clock(seconds)
    return string.format("%d:%04.1f", math.floor(seconds // 60), seconds % 60)
end

local function lantern(i)
    return world.find("Lantern " .. i):script()
end

function on_start(self)
    self.frozen, self.paused, self.finished = false, false, false
    self.lit, self.count, self.time = {}, 0, 0.0
    self.message, self.message_time, self.flash, self.safe = "", 0.0, 0.0, 0.0
    self.restored = false

    events.subscribe("lantern.touched", function(p) self:light_lantern(p.index) end)
    events.subscribe("wisp.hit", function() self:hit() end)
    events.subscribe("physics.contact_begin", function(p)
        local summit = world.find("Summit")
        local player = world.find("Player")
        local pair = (p.a == summit and p.b == player) or (p.b == summit and p.a == player)
        if pair and self.count == self.total and not self.finished then
            self:win()
        end
    end)
    audio.play(SOUNDS .. "ambient.wav", { loop = true, group = "music", volume = 0.6 })
end

function say(self, text, seconds)
    self.message, self.message_time = text, seconds or 4.0
end

-- ---- saving -----------------------------------------------------------------------------------

function write_save(self)
    save.set("lit", self.lit)
    save.set("count", self.count)
    save.set("time", self.time)
    save.set("checkpoint", self.checkpoint)
    save.set("finished", self.finished)
    save.write(self.slot)
end

-- The title screen sets "continue" before loading this scene.
function restore(self)
    self.checkpoint = world.find("Player"):position()
    if save.get("continue") and save.read(self.slot) then
        self.lit = save.get("lit", {})
        self.time = save.get("time", 0.0)
        for i = 1, self.total do
            if self.lit[i] then
                self.count = self.count + 1
                lantern(i):ignite(true)
            end
        end
        self.checkpoint = save.get("checkpoint", self.checkpoint)
        world.find("Player"):set_position(self.checkpoint)
        if self.count == self.total then events.emit("gate.open", nil) end
        self:say("Welcome back")
    else
        for i = 1, self.total do self.lit[i] = false end
        self:say("Light the five lanterns. Follow the blue sparks.", 7)
    end
end

-- ---- game events ------------------------------------------------------------------------------

function light_lantern(self, i)
    if self.lit[i] or self.finished then return end
    self.lit[i] = true
    self.count = self.count + 1
    lantern(i):ignite(false)
    local post = world.find("Lantern " .. i):position()
    local ground = terrain.height(post.x, post.z + 1.5) or post.y
    self.checkpoint = Vec3(post.x, ground + 0.95, post.z + 1.5)
    if self.count == self.total then
        events.emit("gate.open", nil) -- graphs/gate: scripts/lantern_hill/gate.aegraph
        self:say("The way to the summit is open!", 6)
    else
        self:say("Lantern lit. Progress saved.")
    end
    self:write_save()
end

function hit(self)
    if self.safe > 0 or self.finished then return end
    self.safe, self.flash = 2.5, 1.0
    audio.play(SOUNDS .. "wisp.wav")
    world.find("Player"):set_position(self.checkpoint)
    self:say(self.count > 0 and "A wisp! Back to the last lantern." or "A wisp! Back to the start.")
end

function win(self)
    self.finished, self.frozen = true, true
    input.set_mouse_captured(false)
    world.find("Summit Flame"):set_visible(true)
    world.find("Summit Light"):light().intensity = 60
    particles.play(world.find("Summit Fire"))
    particles.burst(world.find("Summit Sparks"), 250)
    audio.play(SOUNDS .. "ending.wav")
    local best = save.get("best_time")
    self.record = not best or self.time < best
    if self.record then save.set("best_time", self.time) end
    self:write_save()
end

function set_paused(self, paused)
    self.paused, self.frozen = paused, paused
    game.time_scale(paused and 0 or 1)
    input.set_mouse_captured(not paused)
    audio.play(SOUNDS .. "click.wav", { group = "ui" })
end

local function new_game()
    save.set("continue", false)
    game.load_scene(LEVEL)
end

-- ---- screen -----------------------------------------------------------------------------------

-- "34 m ahead" to the closest unlit lantern, or to the gate once all are lit.
local function compass(self)
    local camera, player = world.find("Camera"), world.find("Player")
    local p = player:world_position()
    local best, target
    for i = 1, self.total do
        if not self.lit[i] then
            local q = world.find("Lantern " .. i):position()
            local d = math.sqrt((q.x - p.x) ^ 2 + (q.z - p.z) ^ 2)
            if not best or d < best then best, target = d, q end
        end
    end
    local label = "Nearest lantern"
    if not target then
        target = world.find("Summit"):position()
        if p.z > 30 or math.abs(p.x) > 14 then target = Vec3(0, 0, 28) end -- the foot of the ramp
        best = math.sqrt((target.x - p.x) ^ 2 + (target.z - p.z) ^ 2)
        label = "Summit"
    end
    local f = camera:forward()
    local dx, dz = target.x - p.x, target.z - p.z
    local angle = math.atan(f.x * dz - f.z * dx, f.x * dx + f.z * dz) -- positive: to the right
    local way = "ahead"
    if math.abs(angle) > 2.4 then way = "behind you"
    elseif angle > 0.45 then way = "to the right"
    elseif angle < -0.45 then way = "to the left" end
    return string.format("%s: %d m %s", label, math.floor(best + 0.5), way)
end

local function hud(self)
    ui.panel({ anchor = "top_left", x = 32, y = 32, size = { 660, 168 } })
    ui.text("LANTERNS  " .. self.count .. " / " .. self.total, { x = 60, y = 50, size = 44, color = GOLD })
    for i = 1, self.total do
        ui.rect({ x = 60 + (i - 1) * 64, y = 108, size = { 48, 16 },
                  color = self.lit[i] and GOLD or { 0.28, 0.27, 0.36 } })
    end
    ui.text(compass(self), { x = 60, y = 146, size = 30, color = DIM })

    ui.panel({ anchor = "top_right", x = -32, y = 32, size = { 210, 84 } })
    ui.text(clock(self.time), { anchor = "top_right", x = -60, y = 50, size = 46 })

    if self.paused then return end -- the menu says it all

    if self.message_time > 0 then
        ui.text(self.message, { anchor = "bottom", y = -110, size = 46, color = GOLD })
    end
    local hint = "WASD walk   Shift run   Mouse look   Esc pause"
    if not input.mouse_captured() then hint = "Click to look around   (Esc pauses)" end
    ui.text(hint, { anchor = "bottom", y = -36, size = 30, color = DIM })
end

local function shade(alpha)
    ui.rect({ anchor = "center", size = { 4000, 1200 }, color = { 0.02, 0.01, 0.05, alpha } })
end

local function button(label, y)
    return ui.button(label, { anchor = "center", y = y, size = { 460, 78 }, font_size = 38,
                              color = { 0.24, 0.20, 0.34 } })
end

local function pause_menu(self)
    shade(0.55)
    ui.panel({ anchor = "center", size = { 640, 600 }, color = { 0.07, 0.06, 0.12, 0.96 } })
    ui.text("PAUSED", { anchor = "center", y = -220, size = 80, color = GOLD })
    if button("Resume", -100) then self:set_paused(false) end
    if button("Back to last lantern", 0) then
        world.find("Player"):set_position(self.checkpoint)
        self:set_paused(false)
    end
    if button("Title screen", 100) then game.load_scene(TITLE) end
    if button("Quit game", 200) then game.quit() end
end

local function ending(self)
    shade(0.35)
    ui.panel({ anchor = "center", size = { 820, 640 }, color = { 0.07, 0.06, 0.12, 0.94 } })
    ui.text("THE HILL IS LIT", { anchor = "center", y = -230, size = 84, color = GOLD })
    ui.text("All five lanterns burn again.", { anchor = "center", y = -145, size = 34, color = DIM })
    ui.text("Time taken  " .. clock(self.time), { anchor = "center", y = -70, size = 52 })
    ui.text(self.record and "A new best time!" or "Best  " .. clock(save.get("best_time", self.time)),
            { anchor = "center", y = -10, size = 34, color = self.record and { 0.5, 0.95, 0.6 } or DIM })
    if button("Play again", 80) then new_game() end
    if button("Title screen", 175) then game.load_scene(TITLE) end
    if button("Quit game", 270) then game.quit() end
end

function on_update(self, dt)
    if not self.restored then -- every other script has started by the first update
        self.restored = true
        self:restore()
    end
    if input.key_pressed("escape") and not self.finished then
        self:set_paused(not self.paused)
    end
    if not self.finished then self.time = self.time + dt end -- dt is 0 while paused
    self.message_time = self.message_time - dt
    self.safe = math.max(0, self.safe - dt)
    self.flash = math.max(0, self.flash - dt * 1.4)

    if self.flash > 0 then
        ui.rect({ anchor = "center", size = { 4000, 1200 }, color = { 0.35, 0.65, 1.0, self.flash * 0.75 } })
    end
    if self.finished then
        ending(self)
    else
        hud(self)
        if self.paused then pause_menu(self) end
    end
end
