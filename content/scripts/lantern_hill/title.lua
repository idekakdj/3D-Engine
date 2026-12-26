-- title.lua: the title screen, on the camera of title.aescene. The camera circles the hill.
properties = {
    slot = "lantern_hill",
    radius = 68.0,
    height = 20.0,
}

local LEVEL = "scenes/lantern_hill/hill.aescene"
local SOUNDS = "samples_game/lantern_hill/sounds/"
local GOLD = { 1.0, 0.78, 0.35 }
local DIM = { 0.78, 0.76, 0.85 }

function on_start(self)
    self.angle = 0.3
    local found = save.read(self.slot) -- false on the very first start
    self.can_continue = found and not save.get("finished", false) and save.get("count", 0) > 0
    self.count = save.get("count", 0)
    self.best = save.get("best_time")
    audio.play(SOUNDS .. "ambient.wav", { loop = true, group = "music", volume = 0.6 })
end

local function start(continue)
    audio.play(SOUNDS .. "click.wav", { group = "ui" })
    save.set("continue", continue)
    game.load_scene(LEVEL)
end

function on_update(self, dt)
    self.angle = self.angle + dt * 0.04
    self.entity:set_position(Vec3(math.sin(self.angle) * self.radius, self.height,
        math.cos(self.angle) * self.radius))
    self.entity:look_at(Vec3(0, 11, 0))

    ui.panel({ anchor = "left", x = 100, size = { 620, 760 }, color = { 0.06, 0.05, 0.11, 0.86 } })
    ui.text("LANTERN HILL", { anchor = "left", x = 410, y = -290, size = 82, color = GOLD, align = "center" })
    ui.text("Five lanterns. One summit.", { anchor = "left", x = 410, y = -215, size = 32, color = DIM,
                                             align = "center" })
    local y = -110
    local function button(label)
        local clicked = ui.button(label, { anchor = "left", x = 180, y = y, size = { 460, 84 }, font_size = 40,
                                           color = { 0.24, 0.20, 0.34 } })
        y = y + 108
        return clicked
    end
    if button("Start") then start(false) end
    if self.can_continue and button("Continue  (" .. self.count .. " / 5)") then start(true) end
    if button("Quit") then game.quit() end

    if self.best then
        ui.text(string.format("Best time  %d:%04.1f", math.floor(self.best // 60), self.best % 60),
                { anchor = "left", x = 410, y = 250, size = 32, color = DIM, align = "center" })
    end
    ui.text("WASD walk, mouse look, Esc pause", { anchor = "left", x = 410, y = 320, size = 28, color = DIM,
                                                   align = "center" })
end
