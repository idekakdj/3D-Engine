-- player.lua — the rolling ball: WASD or arrow keys, kept inside the arena.
properties = { speed = 7.0, acceleration = 10.0, half_width = 7.3, half_depth = 5.3, radius = 0.5 }

function on_start(self)
    self.velocity = Vec3(0)
end

function on_update(self, dt)
    local x = input.axis("d", "a") + input.axis("right", "left")
    local z = input.axis("s", "w") + input.axis("down", "up")
    local wish = Vec3(x, 0, z)
    if wish:length2() > 0 then
        wish = wish:normalized() * self.speed
    end
    local v = self.velocity
    v = v + (wish - v) * math.min(self.acceleration * dt, 1)

    local e = self.entity
    local p = e:position()
    local n = p + v * dt
    if math.abs(n.x) > self.half_width then
        n.x = math.max(-self.half_width, math.min(self.half_width, n.x))
        v.x = 0
    end
    if math.abs(n.z) > self.half_depth then
        n.z = math.max(-self.half_depth, math.min(self.half_depth, n.z))
        v.z = 0
    end
    self.velocity = v

    local step = n - p
    local distance = step:length()
    if distance > 1e-5 then
        local axis = Vec3.up():cross(step / distance)
        e:set_position(n)
        e:set_rotation((Quat.angle_axis(distance / self.radius, axis) * e:rotation()):normalized())
    end
end
