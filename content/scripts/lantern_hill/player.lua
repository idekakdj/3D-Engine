-- player.lua: first-person walking. Mouse to look (arrow keys work too), WASD to walk,
-- Shift to run. The entity is a character controller; the camera and a small lamp follow it.
properties = {
    speed       = 3.6,   -- walking speed, metres per second
    run_speed   = 6.0,   -- with Shift held
    sensitivity = 0.12,  -- degrees per pixel of mouse movement
    eye         = 0.75,  -- eye height above the middle of the body
    yaw         = 0.0,   -- starting heading in degrees (0 = north)
}

local STEPS = { "samples_game/lantern_hill/sounds/step_a.wav", "samples_game/lantern_hill/sounds/step_b.wav" }

function on_start(self)
    self.pitch = 0.0
    self.stride = 0.0
    self.foot = 1
    self.director = world.find("Director")
    input.set_mouse_captured(true)
end

-- The director sets `frozen` while the game is paused or over.
local function frozen(self)
    local d = self.director and self.director:script()
    return d ~= nil and d.frozen == true
end

function on_update(self, dt)
    local e = self.entity
    local move = Vec3(0, 0, 0)

    if not frozen(self) then
        if input.mouse_captured() then
            local d = input.mouse_delta()
            self.yaw = self.yaw - d.x * self.sensitivity
            self.pitch = math.max(-70, math.min(70, self.pitch - d.y * self.sensitivity))
        end
        self.yaw = self.yaw + input.axis("right", "left") * -100 * dt
        self.pitch = math.max(-70, math.min(70, self.pitch + input.axis("up", "down") * 60 * dt))

        local yaw = math.rad(self.yaw)
        local forward = Vec3(-math.sin(yaw), 0, -math.cos(yaw))
        local right = Vec3(math.cos(yaw), 0, -math.sin(yaw))
        move = forward * input.axis("w", "s") + right * input.axis("d", "a")
        if move:length2() > 0 then
            move = move:normalized() * (input.key_down("shift") and self.run_speed or self.speed)
        end
    end
    physics.move_character(e, move)

    -- A footstep every couple of metres.
    self.stride = self.stride + move:length() * dt
    if self.stride > 2.2 then
        self.stride = 0.0
        self.foot = 3 - self.foot
        audio.play(STEPS[self.foot], { volume = 0.35 })
    end

    local eye = e:world_position() + Vec3(0, self.eye + math.sin(self.stride * 2.8) * 0.03, 0)
    local camera = world.find("Camera")
    if camera then
        camera:set_world_position(eye)
        camera:set_rotation(Quat.angle_axis(math.rad(self.yaw), Vec3(0, 1, 0))
            * Quat.angle_axis(math.rad(self.pitch), Vec3(1, 0, 0)))
    end
    local lamp = world.find("Player Lamp")
    if lamp then lamp:set_world_position(eye + Vec3(0, 0.3, 0)) end
end
