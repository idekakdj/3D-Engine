-- lantern.lua: the trigger around a lantern post. Walking into it tells the director, which
-- then calls ignite(). The lantern's other parts are separate entities found by name.
properties = {
    index      = 1,
    brightness = 28.0, -- light intensity once lit
}

local SOUND = "samples_game/lantern_hill/sounds/lantern.wav"

local function part(self, what)
    return world.find("Lantern " .. self.index .. " " .. what)
end

function on_start(self)
    self.lit = false
    events.subscribe("physics.contact_begin", function(p)
        local other = p.a == self.entity and p.b or p.b == self.entity and p.a
        if other and other:name() == "Player" then
            events.emit("lantern.touched", { index = self.index })
        end
    end)
end

-- quiet = true when a saved game is restored: no sound, no sparks.
function ignite(self, quiet)
    if self.lit then return end
    self.lit = true
    part(self, "Flame"):set_visible(true)
    part(self, "Glass"):set_visible(false)
    particles.play(part(self, "Fire"))
    particles.stop(part(self, "Beacon"))
    if not quiet then
        particles.burst(part(self, "Burst"), 120)
        audio.play_at(self.entity, SOUND, { min_distance = 4, max_distance = 80 })
    end
end

function on_update(self, dt)
    if self.lit then
        local t = time.time * 9 + self.index * 2
        part(self, "Light"):light().intensity =
            self.brightness * (1.0 + 0.07 * math.sin(t) + 0.05 * math.sin(t * 2.7))
    end
end
