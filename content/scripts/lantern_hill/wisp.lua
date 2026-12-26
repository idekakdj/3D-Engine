-- wisp.lua: the hazard. A wisp drifts between where it was placed and (to_x, to_z); touching it
-- sends you back to the last lantern. Distance is checked here, no physics body needed.
properties = {
    to_x  = 0.0,
    to_z  = 0.0,
    phase = 0.0,  -- so the wisps do not move in step
    speed = 1.7,  -- metres per second
    reach = 1.1,  -- how close is "touching"
}

function on_start(self)
    self.from = self.entity:position()
    self.to = Vec3(self.to_x, 0, self.to_z)
    self.clock = self.phase * 3
end

function on_update(self, dt)
    self.clock = self.clock + dt
    local a, b = self.from, self.to
    local length = math.max(1.0, math.sqrt((b.x - a.x) ^ 2 + (b.z - a.z) ^ 2))
    local k = 0.5 - 0.5 * math.cos(self.clock * self.speed * math.pi / length)
    local x = a.x + (b.x - a.x) * k + math.sin(self.clock * 1.9) * 0.35
    local z = a.z + (b.z - a.z) * k + math.cos(self.clock * 1.4) * 0.35
    local y = (terrain.height(x, z) or 0) + 1.1 + math.sin(self.clock * 2.6) * 0.25
    self.entity:set_position(Vec3(x, y, z))

    local player = world.find("Player")
    if player and dt > 0 then
        local p = player:world_position()
        if (p.x - x) ^ 2 + (p.z - z) ^ 2 < self.reach ^ 2 then
            events.emit("wisp.hit", nil)
        end
    end
end
