-- game.lua — Coin Run: collect every coin as fast as you can. Score, timer, win screen, best time.
properties = { slot = "coin_run" }

local GOLD = { 1.0, 0.82, 0.25 }
local DIM = { 0.72, 0.76, 0.84 }

local function clock(seconds)
    return string.format("%d:%05.2f", math.floor(seconds // 60), seconds % 60)
end

function on_start(self)
    self.total = 0
    while world.find("Coin " .. (self.total + 1)) do
        self.total = self.total + 1
    end
    self.score, self.time, self.won = 0, 0, false
    save.read(self.slot) -- nothing to read on the first run
    self.best = save.get("best_time")
    events.subscribe("coin.collected", function()
        self.score = self.score + 1
        if self.score == self.total then
            self:win()
        end
    end)
end

function win(self)
    self.won = true
    game.time_scale(0) -- the ball and coins freeze; the UI keeps running
    audio.play("sounds/hop.wav")
    if not self.best or self.time < self.best then
        self.best = self.time
        self.record = true
        save.set("best_time", self.best)
        save.write(self.slot)
    end
end

local function hud(self)
    ui.panel({ anchor = "top_left", x = 32, y = 32, size = { 360, 148 } })
    ui.text("COINS", { anchor = "top_left", x = 60, y = 52, size = 30, color = DIM })
    ui.text(self.score .. " / " .. self.total, { anchor = "top_left", x = 364, y = 44, size = 52, color = GOLD,
                                                 align = "right" })
    ui.bar(self.score / math.max(self.total, 1), { anchor = "top_left", x = 60, y = 126, size = { 304, 22 },
                                                   color = GOLD })

    ui.panel({ anchor = "top_right", x = -32, y = 32, size = { 300, 148 } })
    ui.text(clock(self.time), { anchor = "top_right", x = -60, y = 48, size = 60 })
    ui.text("BEST " .. (self.best and clock(self.best) or "--"),
            { anchor = "top_right", x = -60, y = 126, size = 28, color = DIM })

    ui.text("WASD / arrows to roll", { anchor = "bottom", y = -28, size = 30, color = DIM })
end

local function win_screen(self)
    ui.rect({ anchor = "center", size = { 4000, 1100 }, color = { 0, 0, 0, 0.45 } })
    ui.panel({ anchor = "center", size = { 640, 500 }, color = { 0.06, 0.08, 0.13, 0.95 } })
    ui.text("YOU WIN!", { anchor = "center", y = -165, size = 100, color = GOLD })
    ui.text("Time " .. clock(self.time), { anchor = "center", y = -60, size = 48 })
    ui.text(self.record and "New best time!" or "Best " .. clock(self.best),
            { anchor = "center", y = 0, size = 34, color = self.record and { 0.4, 0.95, 0.55 } or DIM })

    if ui.button("Restart", { anchor = "center", y = 85, size = { 360, 80 }, font_size = 40 })
        or input.key_pressed("enter") then
        game.restart()
    end
    if ui.button("Quit", { anchor = "center", y = 180, size = { 360, 68 }, font_size = 32,
                           color = { 0.22, 0.25, 0.33 } }) then
        game.quit()
    end
end

function on_update(self, dt)
    if not self.won then
        self.time = self.time + dt
    end
    hud(self)
    if self.won then
        win_screen(self)
    end
end
