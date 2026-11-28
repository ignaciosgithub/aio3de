# Copyright (c) Contributors to the Open 3D Engine Project.
# For complete copyright and license terms please see the LICENSE at the root of this distribution.
# SPDX-License-Identifier: Apache-2.0 OR MIT

import json
import math
import random
from pathlib import Path


def main():
    output_path = Path(__file__).resolve().parents[2] / "AIModels" / "tour_steering.jsonl"
    rng = random.Random(0xA10B01)
    with output_path.open("w", encoding="utf-8") as output:
        for _ in range(2000):
            x, y, z = (rng.uniform(-1.0, 1.0) for _ in range(3))
            length = math.sqrt(x * x + y * y + z * z) or 1.0
            x, y, z = x / length, y / length, z / length
            distance = rng.uniform(0.0, 100.0)
            line_of_sight = rng.choice((0.0, 1.0))
            speed = rng.uniform(0.0, 10.0)
            cos_angle = rng.uniform(-1.0, 1.0)
            unseen = rng.uniform(0.0, 2.0)
            sample = {
                "inputs": {
                    "to_target_local_x": x,
                    "to_target_local_y": y,
                    "to_target_local_z": z,
                    "distance_50": min(distance / 50.0, 2.0),
                    "line_of_sight": line_of_sight,
                    "own_speed_10": speed / 10.0,
                    "cos_angle_to_target": cos_angle,
                    "time_since_seen_2": unseen / 2.0,
                },
                "outputs": {
                    "move_local_x": max(-1.0, min(1.0, x * 1.5)),
                    "move_local_y": max(-1.0, min(1.0, (distance - 12.0) * 0.08)),
                    "turn": max(-1.0, min(1.0, -x * 2.0)),
                    "shoot": 1.0 if line_of_sight > 0.5 and cos_angle > 0.94 and distance <= 50.0 else 0.0,
                    "jump": 0.0,
                },
            }
            output.write(json.dumps(sample, separators=(",", ":")) + "\n")
    print(f"Wrote 2000 deterministic samples to {output_path}")


if __name__ == "__main__":
    main()
