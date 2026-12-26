-- coin.lua — a spinning coin: the Player collects it by rolling over it.
properties = { reach = 0.9, spin = 150.0 }

function on_start(self)
    self.player = world.find("Player")
    self.base = self.entity:position()
    self.age = self.base.x * 0.4 -- out of step with the others
end

function on_update(self, dt)
    local e = self.entity
    self.age = self.age + dt
    e:set_rotation(Quat.angle_axis(math.rad(self.spin) * self.age, Vec3.up()))
    e:set_position(self.base + Vec3(0, math.sin(self.age * 2.5) * 0.12, 0))

    if not self.collected and self.player then
        local d = self.player:position() - self.base
        d.y = 0
        if d:length() < self.reach then
            self.collected = true
            audio.play("sounds/coin.wav")
            events.emit("coin.collected", {})
            local sparkle = world.find("Coin Sparkle")
            if sparkle then
                sparkle:set_position(self.base)
                particles.burst(sparkle, 40)
            end
            e:destroy()
        end
    end
end
