-- Copyright (c) Contributors to the Open 3D Engine Project.
-- SPDX-License-Identifier: Apache-2.0 OR MIT

-- Copyright (c) Contributors to the Open 3D Engine Project.
-- For complete copyright and license terms please see the LICENSE at the root of this distribution.
-- SPDX-License-Identifier: Apache-2.0 OR MIT

local FlyCamera = {
    Properties = {
        MoveSpeed = { default = 8.0 },
        FastMoveSpeed = { default = 24.0 },
        LookSensitivity = { default = 0.12 },
    },
}

local function connectAxis(self, name, field, accumulate)
    local handler = {
        OnPressed = function(_, value)
            if accumulate then
                self.input[field] = self.input[field] + value
            else
                self.input[field] = value
            end
        end,
        OnHeld = function(_, value)
            if accumulate then
                self.input[field] = self.input[field] + value
            else
                self.input[field] = value
            end
        end,
        OnReleased = function(_, _)
            if not accumulate then
                self.input[field] = 0.0
            end
        end,
    }
    self.handlers[#self.handlers + 1] =
        InputEventNotificationBus.Connect(handler, InputEventNotificationId(name))
end

function FlyCamera:OnActivate()
    self.input = {
        forward = 0.0,
        right = 0.0,
        up = 0.0,
        down = 0.0,
        fast = 0.0,
        lookX = 0.0,
        lookY = 0.0,
    }
    self.yaw = 0.0
    self.pitch = 0.0
    self.handlers = {}

    connectAxis(self, "MoveForward", "forward", false)
    connectAxis(self, "MoveRight", "right", false)
    connectAxis(self, "FlyUp", "up", false)
    connectAxis(self, "FlyDown", "down", false)
    connectAxis(self, "FastMove", "fast", false)
    connectAxis(self, "LookX", "lookX", true)
    connectAxis(self, "LookY", "lookY", true)
    self.tickHandler = TickBus.Connect(self)
end

function FlyCamera:OnTick(deltaTime)
    self.yaw = self.yaw - self.input.lookX * self.Properties.LookSensitivity
    self.pitch = math.max(-85.0, math.min(85.0,
        self.pitch - self.input.lookY * self.Properties.LookSensitivity))
    self.input.lookX = 0.0
    self.input.lookY = 0.0

    TransformBus.Event.SetLocalRotation(
        self.entityId, Vector3(Math.DegToRad(self.pitch), 0.0, Math.DegToRad(self.yaw)))
    local transform = TransformBus.Event.GetWorldTM(self.entityId)
    local move = transform:GetBasisY() * self.input.forward
        + transform:GetBasisX() * self.input.right
        + Vector3(0.0, 0.0, self.input.up - self.input.down)
    if move:GetLengthSq() > 1.0 then
        move = move:GetNormalized()
    end
    local speed = self.input.fast > 0.5 and self.Properties.FastMoveSpeed or self.Properties.MoveSpeed
    TransformBus.Event.SetWorldTranslation(
        self.entityId,
        TransformBus.Event.GetWorldTranslation(self.entityId) + move * speed * deltaTime)
end

function FlyCamera:OnDeactivate()
    if self.tickHandler then
        self.tickHandler:Disconnect()
        self.tickHandler = nil
    end
    for _, handler in ipairs(self.handlers or {}) do
        handler:Disconnect()
    end
    self.handlers = {}
end

return FlyCamera
