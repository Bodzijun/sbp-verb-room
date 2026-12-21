#pragma once

// R080-F2: scenes of the R080-F1 study (out/R080/F1/scenes) for the composite-opening tests of
// findMotionAnchors. aperture::studio is the one-door reference R0; the double-leaf door, the leaf
// with its switching transom, the door plus window and the chain of rooms are derived from it in
// motion_aperture_test.inc. aperture::corridor is the Manual example "Two halls and a corridor".
namespace verb::test::aperture {

inline constexpr char studio[] = R"room(sr 48000
length 3.0
height 3.2
temp 20
humidity 50
order 2
rays 100000
seed 101
detect_radius 0.8
diffraction 1
material Control_wall 0.25 0.35 0.50 0.60 0.65 0.65 0.60 0.15 0.50
class Control_wall 5
material Live_wall 0.12 0.10 0.08 0.08 0.09 0.10 0.10 0.10 0.40
class Live_wall 2
material Hall_wall 0.04 0.04 0.05 0.05 0.06 0.06 0.07 0.05 0.30
class Hall_wall 0
material Studio_partition 0.10 0.10 0.08 0.08 0.09 0.10 0.10 0.08 0.35
class Studio_partition 0
material Parquet_floor 0.15 0.11 0.10 0.07 0.06 0.07 0.07 0.05 0.30
class Parquet_floor 2
material Carpet 0.05 0.10 0.25 0.45 0.65 0.70 0.70 0.20 0.60
class Carpet 4
material Ceiling_tiles 0.10 0.30 0.55 0.70 0.75 0.75 0.70 0.10 0.50
class Ceiling_tiles 5
material Wooden_door 0.14 0.10 0.06 0.08 0.10 0.10 0.10 0.10 0.30
class Wooden_door 2
transmit Wooden_door 12 15 17 19 21 22 22
material Window_glass 0.18 0.06 0.04 0.03 0.02 0.02 0.02 0.05 0.10
class Window_glass 1
transmit Window_glass 18 22 26 30 32 30 30
material Open_aperture 0 0 0 0 0 0 0 0 0
class Open_aperture 7
transmit Open_aperture 0 0 0 0 0 0 0
floor Parquet_floor
ceiling Live_wall
#@verbroom-editor-v2 ceilingExtent walls
zone floor Carpet 0 0 5 0 5 6 0 6
zone ceiling Ceiling_tiles 0 0 5 0 5 6 0 6
wall 0 0 5 0 Control_wall
wall 5 0 12 0 Live_wall
wall 12 0 12 6 Live_wall
wall 12 6 5 6 Live_wall
wall 5 6 0 6 Control_wall
wall 0 6 0 0 Control_wall
wall 5 0 5 2.3 Studio_partition
wall 5 3.7 5 6 Studio_partition
wall 5 2.3 5 3.7 Studio_partition 2.2 3.2
wall 5 2.3 5 3.7 Wooden_door 0 2.2
listener 2.5 3.0 1.4 0
source Live_Src 8.5 3.0 1.5 180 0 0 0
receiver L 2.5 3.09 1.4 30 0.5 0 0
receiver R 2.5 2.91 1.4 -30 0.5 0 0
#@verbroom-editor-v1 wall 9 "Studio Door" "Studio_Door" 0 0
#@verbroom-editor-v2 stateAxis 1 "Door" interp linear minMs 50
#@verbroom-editor-v2 stateKey 1 0 "Closed" pos 0
#@verbroom-editor-v2 stateKey 1 1 "Open" pos 1
#@verbroom-editor-v2 stateSet 1 1 group "Studio_Door" Open_aperture
)room";

inline constexpr char corridor[] = R"room(sr 48000
length 6.0
height 6.5
temp 20
humidity 50
order 2
rays 100000
seed 104
detect_radius 0.9
diffraction 1
material HallA_wall 0.30 0.35 0.45 0.50 0.55 0.55 0.50 0.20 0.55
class HallA_wall 5
material Corridor_wall 0.04 0.05 0.06 0.06 0.07 0.08 0.08 0.10 0.40
class Corridor_wall 0
material HallB_wall 0.04 0.04 0.05 0.05 0.06 0.06 0.07 0.05 0.30
class HallB_wall 0
material Studio_partition 0.06 0.08 0.08 0.08 0.09 0.10 0.10 0.05 0.35
class Studio_partition 0
material Carpet 0.05 0.10 0.25 0.45 0.65 0.70 0.70 0.20 0.60
class Carpet 4
material Ceiling_tiles 0.10 0.30 0.55 0.70 0.75 0.75 0.70 0.10 0.50
class Ceiling_tiles 5
material Corridor_door 0.14 0.12 0.10 0.10 0.10 0.11 0.11 0.15 0.45
class Corridor_door 2
transmit Corridor_door 7 8 9 9.5 10 10.5 10.5
material Open_aperture 0 0 0 0 0 0 0 0 0
class Open_aperture 7
transmit Open_aperture 0 0 0 0 0 0 0
floor HallB_wall
ceiling HallB_wall
#@verbroom-editor-v2 ceilingExtent walls
zone floor Carpet 0 0 8 0 8 8 0 8
zone ceiling Ceiling_tiles 0 0 8 0 8 8 0 8
wall 0 0 8 0 HallA_wall
wall 8 0 8 2.8 HallA_wall
wall 8 2.8 10.5 2.8 Corridor_wall
wall 10.5 2.8 10.5 -5 HallB_wall
wall 10.5 -5 28.5 -5 HallB_wall
wall 28.5 -5 28.5 13 HallB_wall
wall 28.5 13 10.5 13 HallB_wall
wall 10.5 13 10.5 5.2 HallB_wall
wall 10.5 5.2 8 5.2 Corridor_wall
wall 8 5.2 8 8 HallA_wall
wall 8 8 0 8 HallA_wall
wall 0 8 0 0 HallA_wall
wall 8 2.8 8 5.2 Studio_partition 2.8 6.5
wall 10.5 2.8 10.5 5.2 Studio_partition 2.8 6.5
wall 8 2.8 8 5.2 Corridor_door 0 2.8
wall 10.5 2.8 10.5 5.2 Corridor_door 0 2.8
listener 5.8 4.0 1.4 0
source HallB_Src 11.7 4.0 1.5 180 0.5 0 0
receiver L 5.8 4.09 1.4 30 0.5 0 0
receiver R 5.8 3.91 1.4 -30 0.5 0 0
#@verbroom-editor-v1 wall 14 "Door Hall A" "Corridor_Doors" 0 0
#@verbroom-editor-v1 wall 15 "Door Hall B" "Corridor_Doors" 0 0
#@verbroom-editor-v2 stateAxis 1 "Corridor doors" interp linear minMs 50
#@verbroom-editor-v2 stateKey 1 0 "Closed" pos 0
#@verbroom-editor-v2 stateKey 1 1 "Open" pos 1
#@verbroom-editor-v2 stateSet 1 1 group "Corridor_Doors" Open_aperture
)room";

} // namespace verb::test::aperture
