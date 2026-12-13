#pragma once

namespace verb::test {

inline constexpr const char* stateWallRoom = R"(
sr 48000
length .65
height 3
seed 119
detect_radius .65
material Shell .24 .24 .24 .24 .24 .24 .24 .2 .6
material Plaster .10 .10 .10 .10 .10 .10 .10 .1 .3
material Brick .08 .08 .08 .08 .08 .08 .08 .1 .3
material Absorber .90 .90 .92 .94 .95 .95 .95 .3 .7
floor Shell
ceiling Shell
wall 0 0 8 0 Plaster
wall 8 0 8 6 Brick
wall 8 6 0 6 Plaster
wall 0 6 0 0 Brick
listener 4 2.4 1.4 0
source Voice 4 4.5 1.5 -90 0
receiver L 4 2.49 1.4 30 .5
receiver R 4 2.31 1.4 -30 .5
#@verbroom-editor-v1 wall 0 "South" "PlasterWalls" 0 0
#@verbroom-editor-v1 wall 2 "North" "PlasterWalls" 0 0
#@verbroom-editor-v2 stateAxis 1 "Wall absorption" interp linear minMs 30
#@verbroom-editor-v2 stateKey 1 0 "Reflecting" pos 0
#@verbroom-editor-v2 stateKey 1 4 "Side treatment" pos .55
#@verbroom-editor-v2 stateKey 1 7 "Absorbing" pos 1
#@verbroom-editor-v2 stateSet 1 4 material Brick Absorber
#@verbroom-editor-v2 stateSet 1 7 group "PlasterWalls" Absorber
#@verbroom-editor-v2 stateSet 1 7 material Brick Absorber
)";

} // namespace verb::test
