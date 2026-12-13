#pragma once

namespace verb::test {

inline constexpr const char* stateDoorRoom = R"(
sr 48000
length 1.25
height 3.2
seed 101
detect_radius 0.8
diffraction 1
material Walls .35 .35 .4 .4 .45 .5 .5 .1 .4
material Door .14 .10 .06 .08 .10 .10 .10 .1 .3
material Aperture 0 0 0 0 0 0 0 0 0
transmit Door 12 15 17 19 21 22 22
transmit Aperture 0 0 0 0 0 0 0
floor Walls
ceiling Walls
wall 0 0 5 0 Walls
wall 5 0 12 0 Walls
wall 12 0 12 6 Walls
wall 12 6 5 6 Walls
wall 5 6 0 6 Walls
wall 0 6 0 0 Walls
wall 5 0 5 2.3 Walls
wall 5 3.7 5 6 Walls
wall 5 2.3 5 3.7 Walls 2.2 3.2
wall 5 2.3 5 3.7 Door 0 2.2
listener 2.5 3 1.4 0
source Live 8.5 3 1.5 180 0
receiver L 2.5 3.09 1.4 30 .5
receiver R 2.5 2.91 1.4 -30 .5
#@verbroom-editor-v1 wall 9 "Door" "Studio_Door" 0 0
#@verbroom-editor-v2 stateAxis 1 "Door" interp linear minMs 30
#@verbroom-editor-v2 stateKey 1 0 "Closed" pos 0
#@verbroom-editor-v2 stateKey 1 1 "Open" pos 1
#@verbroom-editor-v2 stateSet 1 1 group "Studio_Door" Aperture
)";

} // namespace verb::test
