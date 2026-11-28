-- Copyright (c) Contributors to the Open 3D Engine Project.
-- SPDX-License-Identifier: Apache-2.0 OR MIT

-- Copyright (c) Contributors to the Open 3D Engine Project.
-- For complete copyright and license terms please see the LICENSE at the root of this distribution.
-- SPDX-License-Identifier: Apache-2.0 OR MIT

local PathFollower = {
    Properties = {
        WaypointA = { default = EntityId() },
        WaypointB = { default = EntityId() },
        Speed = { default = 3.0 },
        RepathInterval = { default = 0.5 },
        ArriveDistance = { default = 0.25 },
    },
}

function PathFollower:OnActivate()
    self.path = {}
    self.waypoint = 1
    self.repathTimer = 0.0
    self.useA = false
    self.tickHandler = TickBus.Connect(self)
end

function PathFollower:OnDeactivate()
    if self.tickHandler then
        self.tickHandler:Disconnect()
        self.tickHandler = nil
    end
end

function PathFollower:Repath()
    local target = self.useA and self.Properties.WaypointA or self.Properties.WaypointB
    if not target:IsValid() or not VoxelNavRequestBus.Broadcast.IsReady() then
        return
    end
    local path = VoxelNavRequestBus.Broadcast.FindPath(
        TransformBus.Event.GetWorldTranslation(self.entityId),
        TransformBus.Event.GetWorldTranslation(target))
    self.path = {}
    for index = 1, #path do
        self.path[index] = path[index]
    end
    self.waypoint = 2
end

function PathFollower:OnTick(deltaTime)
    self.repathTimer = self.repathTimer - deltaTime
    if self.repathTimer <= 0.0 then
        self.repathTimer = self.Properties.RepathInterval
        self:Repath()
    end

    if self.waypoint > #self.path then
        local target = self.useA and self.Properties.WaypointA or self.Properties.WaypointB
        if target:IsValid()
            and (TransformBus.Event.GetWorldTranslation(target)
                - TransformBus.Event.GetWorldTranslation(self.entityId)):GetLength()
                <= self.Properties.ArriveDistance
        then
            self.useA = not self.useA
            self.repathTimer = 0.0
        end
        return
    end

    local position = TransformBus.Event.GetWorldTranslation(self.entityId)
    local toTarget = self.path[self.waypoint] - position
    local distance = toTarget:GetLength()
    if distance <= self.Properties.ArriveDistance then
        self.waypoint = self.waypoint + 1
        return
    end
    local step = math.min(distance, self.Properties.Speed * deltaTime)
    TransformBus.Event.SetWorldTranslation(self.entityId, position + toTarget * (step / distance))
end

return PathFollower
