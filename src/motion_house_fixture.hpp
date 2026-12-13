#pragma once

namespace verb::test {

inline constexpr char motionHouse[] = R"room(sr 48000
length 1.2
height 3
order 2
detect_radius .45
material shell .18 .2 .24 .3 .38 .42 .48 .1 .5
transmit shell 23 25 27 29 30 31 32
material leaf .1 .1 .12 .14 .16 .18 .2 .1 .4
transmit leaf 12 14 16 18 20 22 24
material open 0 0 0 0 0 0 0 0 0
transmit open 0 0 0 0 0 0 0
floor shell
ceiling shell
wall 0 0 6 0 shell
wall 6 0 6 6 shell
wall 6 6 4 6 shell
wall 4 6 2 6 leaf
wall 2 6 0 6 shell
wall 0 6 0 0 shell
listener 3 3 1.5 90
source Inside 3.2 1.2 1.5 90 0 0 0
source Outside 4 9.2 1.5 -90 0 0 0
receiver L 2.95 3 1.5 35 .3 0 0
receiver R 3.05 3 1.5 145 .3 0 0
#@verbroom-editor-v1 wall 3 "" "Door" 0 0
#@verbroom-editor-v1 wall 5 "" "Side" 0 0
#@verbroom-editor-v2 stateAxis 1 "Door" interp linear minMs 50
#@verbroom-editor-v2 stateKey 1 0 "Closed" pos 0
#@verbroom-editor-v2 stateKey 1 1 "Open" pos 1
#@verbroom-editor-v2 stateSet 1 1 group "Door" open
)room";

} // namespace verb::test
