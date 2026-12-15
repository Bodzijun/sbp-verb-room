#pragma once

inline int testR075ListenerLinks() {
    using namespace v04dtest;
    constexpr int listener = verbp::kListener;
    const int before = fails;
    auto proc = makeProc(4);
    check(proc != nullptr, "R075 L1 processor ready");
    if (!proc) return 1;
    auto& p = *proc;
    auto& es = p.getEditorSession();
    const auto send = [&](const char* json) { return es.run(cmd(json)); };
    const auto path = [&](int o) { return p.getMovementPath(o); };
    const auto bothLinked = [&] { return path(0).follow.target == listener && path(1).follow.target == listener; };
    check(!send(R"({"op":"path.link","object":0,"target":32})").ok, "R075 rejects Listener without a path");
    check(send(R"({"op":"path.set","object":32,"points":[[2,3,1.5],[6,3,1.5]],"enabled":true,"smooth":false})").ok,
          "R075 creates an enabled Listener path");
    check(send(R"({"op":"path.link","object":32,"target":0})").field == "object" &&
          send(R"({"op":"path.link","objects":[0,32],"target":32})").field == "objects" && !path(0).follow.active(),
          "R075 Listener cannot follow, including in a batch");
    check(send(R"({"op":"path.link","object":0,"target":0})").field == "target" &&
          send(R"({"op":"path.link","object":0,"target":31})").field == "target",
          "R075 rejects self links and missing source targets");
    check(send(R"({"op":"path.link","objects":[0,1],"target":32,"offset":[0.4,0.2,0.3]})").ok &&
          bothLinked() && !path(0).follow.listenerFrame &&
          es.undo().ok && !path(0).follow.active() && !path(1).follow.active() && es.redo().ok && bothLinked(),
          "R075 batch link to Listener defaults to path frame, with atomic Undo and Redo");
    check(send(R"({"op":"path.link","object":2,"target":0})").field == "target", "R075 rejects chains through Listener followers");
    check(send(R"({"op":"path.setFollow","object":0,"frame":"world"})").field == "frame" &&
          send(R"({"op":"path.link","object":2,"target":0,"frame":"listener"})").field == "frame",
          "R075 rejects unknown frames and Listener frame on source targets");
    check(send(R"({"op":"path.setFollow","object":1,"frame":"listener"})").ok && path(1).follow.listenerFrame,
          "R075 edits the frame without replacing the link");
    auto straight = path(listener);
    setP(p, "lpath", 0.25);
    setP(p, "s1path", 0.9);
    setP(p, "laz", 90);
    check(send(R"({"op":"path.unlink","object":1})").ok && !path(1).follow.active() && path(1).points.size() == 64 &&
          dist3(path(1).points.front(), {1.8, 3.4, 1.8}) < 1e-6 && es.undo().ok && bothLinked(),
          "R075 unlink bakes the Listener yaw frame and Undo restores it");
    check(send(R"({"op":"path.unlinkAll","target":32})").ok && path(0).points.size() == 64 && path(1).points.size() == 64 &&
          es.undo().ok && bothLinked(), "R075 unlink-all detaches both followers in one step");
    check(send(R"({"op":"path.clear","object":32})").ok && path(listener).points.empty() &&
          !path(0).follow.active() && !path(1).follow.active() && path(0).points.size() == 64 && path(1).points.size() == 64 &&
          es.undo().ok && bothLinked() && path(listener) == straight && es.redo().ok &&
          path(listener).points.empty() && !path(0).follow.active() && es.undo().ok,
          "R075 clearing Listener path detaches both followers in the same Undo and Redo step");

    E12PlayHead head;
    p.setPlayHead(&head);
    juce::AudioBuffer<float> audio(4, 128);
    juce::MidiBuffer midi;
    auto process = [&](int blocks) {
        for (int b = 0; b < blocks; ++b) {
            audio.clear();
            stage2Process(p, audio, midi);
            if (head.playing) head.samples += 128;
        }
    };
    setP(p, "lpath", 0.25);
    process(90);
    check(dist3(p.livePosition(0), {3.4, 3.2, 1.8}) < 2e-6 &&
          dist3(p.livePosition(1), {2.8, 3.4, 1.8}) < 2e-6,
          "R075 straight line uses Listener Position and Forward/Left/Up in both frames");
    setP(p, "laz", -90);
    process(90);
    check(dist3(p.livePosition(0), {3.4, 3.2, 1.8}) < 2e-6 &&
          dist3(p.livePosition(1), {3.2, 2.6, 1.8}) < 2e-6,
          "R075 automating Manual Yaw rotates only the Listener-frame offset");
    auto vertical = straight;
    vertical.points = {{2, 3, 1.5}, {2, 4, 1.5}, {2, 4, 2.0}};
    auto held = followerPoseAt(compiled(path(0), vertical), 0.9, 0, 3.0);
    check(dist3(held, {1.8, 4.4, 2.15}) < 2e-6, "R075 path frame holds the horizontal tangent across a vertical segment");

    auto arc = circle(p.getDisplayScene(), 3, 4, 1.5, 1.5, false, 4);
    p.setMovementPath(listener, arc);
    setP(p, "lpath", 0.23);
    process(90);
    check(dist3(p.livePosition(0), followerPoseAt(compiled(path(0), arc), (double)0.23f, 0, 3.0)) < 2e-5,
          "R075 closed curve uses the held segment heading");
    auto coupled = straight;
    coupled.group = 3;
    p.setMovementPath(2, coupled);
    p.setMovementPath(listener, coupled);
    setP(p, "s3path", 0.5);
    process(90);
    check(dist3(p.livePosition(0), {4.4, 3.2, 1.8}) < 2e-5, "R075 Listener links inherit the Coupling driver");
    p.setMovementPath(2, {});

    arc.endless = true;
    arc.orient = true;
    setP(p, "laz", 25);
    setP(p, "lpath", 0.125);
    p.setMovementPath(listener, arc);
    head.playing = true;
    const auto pathFrame = compiled(path(0), arc);
    const auto yawFrame = compiled(path(1), arc);
    double endlessError = 0.0;
    const auto allocs = stage2AudioAllocations;
    for (int b = 0; b < 180; ++b) {
        const double phase = verbp::endlessTransportPhase(head.samples, 48000, 4);
        process(1);
        endlessError = std::max({endlessError,
            dist3(p.livePosition(0), followerPoseAt(pathFrame, 0.125, phase, 3.0)),
            dist3(p.livePosition(1), followerPoseAt(yawFrame, 0.125, phase, 3.0, nullptr, p.liveAzimuth(listener)))});
    }
    check(endlessError < 2e-6 && stage2AudioAllocations == allocs,
          "R075 Endless arc follows transport and Along path Yaw without audio allocations");

    arc.orient = false;
    arc.lookAt = arc.lookPoint = true;
    arc.lookPos = {3, 4, 1.5};
    arc.lfo.enabled = true;
    arc.lfo.depth = 0.1;
    arc.wander.enabled = true;
    arc.wander.ampHorizM = 0.2;
    arc.wander.ampVertM = 0.1;
    p.setMovementPath(listener, arc);
    auto noWander = path(0);
    noWander.follow.offset = {};
    noWander.follow.followWander = false;
    p.setMovementPath(0, noWander);
    setP(p, "mode", 1.0);
    process(360);
    bool creativeOK = true, displaced = false;
    for (int b = 0; b < 120; ++b) {
        const double sec = (double)head.samples / 48000;
        const double phase = verbp::endlessTransportPhase(head.samples, 48000, 4);
        const double u = arc.lfo.applyToU(pathFrame.endlessEffectiveU(0.125, phase), sec, true, 1.0);
        process(1);
        const auto undisplaced = pathFrame.evaluateSingleLapArcFraction(u);
        const auto actual = p.livePosition(1);
        double dx, dy, dz, look;
        verbp::followOffsetDelta(p.liveAzimuth(listener), path(1).follow.offset, dx, dy, dz);
        const verbp::PathPoint shared{actual[0] - dx, actual[1] - dy, actual[2] - dz};
        const bool valid = verbp::lookAtYaw(shared[0], shared[1], 3, 4, look);
        creativeOK &= dist3(p.livePosition(0), undisplaced) < 2e-6 && valid &&
            std::abs(std::remainder(look + 25 - p.liveAzimuth(listener), 360.0)) < 2e-5;
        displaced |= dist3(shared, undisplaced) > 0.01;
    }
    check(creativeOK && displaced, "R075 Creative LFO and optional Wander share the Listener pose and Look at yaw");
    arc.lookPoint = false;
    arc.lookTarget = 1;
    p.setMovementPath(listener, arc);
    process(12);
    check(std::abs(p.liveAzimuth(listener) - 25) < 2e-5, "R075 circular Look at uses the Listener's manual yaw");
    arc.enabled = false;
    p.setMovementPath(listener, arc);
    setP(p, "s1x", 4);
    setP(p, "s1y", 4);
    setP(p, "s1z", 1.5);
    process(320);
    const verbp::PathPoint staticPosition{p.apvts.getRawParameterValue("s1x")->load(),
                                          p.apvts.getRawParameterValue("s1y")->load(),
                                          p.apvts.getRawParameterValue("s1z")->load()};
    check(path(0).follow.active() && dist3(p.livePosition(0), staticPosition) < 2e-5,
          "R075 a disabled target leaves the source static without dropping its link");
    check(send(R"({"op":"path.link","object":2,"target":32})").field == "target", "R075 rejects linking to a disabled Listener path");
    p.setPlayHead(nullptr);
    setP(p, "mode", 0);
    p.setMovementPath(listener, straight);
    check(send(R"({"op":"source.remove","index":2})").ok && bothLinked(),
          "R075 source deletion preserves the Listener sentinel");
    juce::MemoryBlock state;
    p.getStateInformation(state);
    auto xml = VerbProcessor::getXmlFromBinary(state.getData(), (int)state.getSize());
    auto xmlTree = juce::ValueTree::fromXml(*xml);
    const auto getFollow = [&](int o) { return xmlTree.getChildWithName("MovementPaths")
        .getChildWithProperty("object", o).getChildWithName("Follow"); };
    check(getFollow(0).isValid() && !getFollow(0).hasProperty("frame") && getFollow(1).getProperty("frame").toString() == "listener",
          "R075 XML omits the default Listener path frame and stores the yaw frame");
    auto restored = makeProc(3);
    check(restored != nullptr, "R075 reload processor ready");
    if (restored) {
        restored->setStateInformation(state.getData(), (int)state.getSize());
        const auto linksMatch = [&] { return restored->getMovementPath(listener) == straight &&
            restored->getMovementPath(0) == path(0) && restored->getMovementPath(1) == path(1); };
        check(waitReady(*restored, 90) && linksMatch(), "R075 project round trip preserves both link frames");
        juce::String error;
        const auto preset = p.getRoomPresetText();
        for (const bool keepIO : {false, true}) {
            restored->setKeepRoutingEnabled(keepIO);
            check(restored->loadRoomPresetText(preset, error) && waitReady(*restored, 90) && linksMatch(),
                  keepIO ? "R075 .verbroom round trip with Keep I/O on" : "R075 .verbroom round trip with Keep I/O off");
        }
        const auto ir = h2test::captureImpulse(*restored, 2, 0, 120, 128);
        const double energy = h2test::channelEnergy(ir[0]) + h2test::channelEnergy(ir[1]);
        check(std::isfinite(energy) && energy > 1e-6, "R075 preset reload renders a finite, nonzero impulse");
        restored->loadSceneText(p.getRoomText(), "R075 geometry", true);
        check(waitReady(*restored, 90) && restored->getDisplayScene().walls.size() == p.getDisplayScene().walls.size() &&
              restored->getDisplayScene().height == p.getDisplayScene().height &&
              restored->getMovementPath(listener).points.empty() && !restored->getMovementPath(0).follow.active(),
              "R075 geometry text reload keeps the room and omits movement paths");
    }
    return fails == before ? 0 : 1;
}
