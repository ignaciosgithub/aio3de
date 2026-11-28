// Copyright (c) Contributors to the Open 3D Engine Project.
// SPDX-License-Identifier: Apache-2.0 OR MIT

// Copyright (c) Contributors to the Open 3D Engine Project.
// For complete copyright and license terms please see the LICENSE at the root of this distribution.
// SPDX-License-Identifier: Apache-2.0 OR MIT

using System;
using AIO3DE;

namespace ToolsTour;

public class TourSpinner : ScriptComponent
{
    private float _time;
    private float _startHeight;

    public float DegreesPerSecond = 90.0f;
    public float BobHeight = 0.35f;
    public float BobFrequency = 1.5f;

    public override void OnActivate()
    {
        _startHeight = Entity.Position.Z;
    }

    public override void OnUpdate(float deltaTime)
    {
        _time += deltaTime;
        Vector3 rotation = Entity.RotationEuler;
        rotation.Z += DegreesPerSecond * deltaTime;
        Entity.RotationEuler = rotation;

        Vector3 position = Entity.Position;
        position.Z = _startHeight + MathF.Sin(_time * BobFrequency) * BobHeight;
        Entity.Position = position;
    }

    public override void OnDeactivate()
    {
    }
}
