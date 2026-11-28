-- Copyright (c) Contributors to the Open 3D Engine Project.
-- SPDX-License-Identifier: Apache-2.0 OR MIT

-- Copyright (c) Contributors to the Open 3D Engine Project.
-- For complete copyright and license terms please see the LICENSE at the root of this distribution.
-- SPDX-License-Identifier: Apache-2.0 OR MIT

local TourGuardSenses = {
    Properties = {
        CameraEntity = { default = EntityId() },
        SightRange = { default = 20.0 },
    },
}

function TourGuardSenses:OnActivate()
    self.tickHandler = TickBus.Connect(self)
end

function TourGuardSenses:OnTick()
    if not self.Properties.CameraEntity:IsValid() then
        return
    end
    local guardPosition = TransformBus.Event.GetWorldTranslation(self.entityId)
    local cameraPosition = TransformBus.Event.GetWorldTranslation(self.Properties.CameraEntity)
    local alert = (cameraPosition - guardPosition):GetLength() <= self.Properties.SightRange
    BehaviorTreeRequestBus.Event.SetBlackboardBool(self.entityId, "alert", alert)
    BehaviorTreeRequestBus.Event.SetBlackboardEntityId(
        self.entityId, "target", self.Properties.CameraEntity)
end

function TourGuardSenses:OnDeactivate()
    if self.tickHandler then
        self.tickHandler:Disconnect()
        self.tickHandler = nil
    end
end

return TourGuardSenses
