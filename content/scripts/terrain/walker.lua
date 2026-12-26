-- terrain/walker.lua: walk a character controller around a terrain with a follow camera.
-- WASD / arrows: walk, Shift: run, Q/E: turn the camera, Space: jump.
properties = {
    speed    = 5.0, -- metres per second
    distance = 9.0, -- camera distance behind the character
    height   = 4.0, -- camera height above the character
    yaw      = 0.0, -- camera heading in degrees
}

function on_update(self, dt)
    local e = self.entity
    if input.available() then
        self.yaw = self.yaw + input.axis("q", "e") * 90 * dt
    end
    local yaw = math.rad(self.yaw)
    local forward = Vec3(-math.sin(yaw), 0, -math.cos(yaw))
    local right = Vec3(math.cos(yaw), 0, -math.sin(yaw))
    local move = Vec3(0, 0, 0)
    if input.available() then
        move = forward * (input.axis("w", "s") + input.axis("up", "down"))
             + right * (input.axis("d", "a") + input.axis("right", "left"))
        if input.key_pressed("space") then physics.jump(e) end
    end
    if move:length2() > 0 then
        move = move:normalized() * (self.speed * (input.key_down("shift") and 2 or 1))
    end
    physics.move_character(e, move)

    local camera = world.find("Camera")
    if camera then
        local target = e:world_position() + Vec3(0, 1.2, 0)
        local eye = target - forward * self.distance + Vec3(0, self.height, 0)
        -- Never let the camera sink into a hill.
        local ground = terrain.height(eye.x, eye.z)
        if ground and eye.y < ground + 1.0 then eye = Vec3(eye.x, ground + 1.0, eye.z) end
        camera:set_world_position(eye)
        camera:look_at(target)
    end
end
