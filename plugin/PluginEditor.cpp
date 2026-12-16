#include "PluginEditor.h"
#include "AmbisonicsOutput.h"

#if VERB_WEB_UI_ENABLED
#include "VerbWebEditor.h"
#endif

#include <algorithm>
#include <cmath>

namespace {
const juce::Colour kBg = skin::bg, kGrid = skin::canvas, kWall = skin::text, kSrc = skin::accent, kLis = skin::rose, kSel = skin::gold;
constexpr int kPanelW = 350;
constexpr int kMaxWalls = 128;

double distPointSeg(juce::Point<float> p, juce::Point<float> a, juce::Point<float> b) {
    const float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    float t = l2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2 : 0.f;
    t = std::min(1.f, std::max(0.f, t));
    return p.getDistanceFrom({a.x + t * dx, a.y + t * dy});
}

double meanOf(const std::array<double, verb::NB>& v) {
    double s = 0;
    for (double x : v) s += x;
    return s / verb::NB;
}

// Material index owned by exactly this surface (a shared material is cloned first, so one segment = one surface).
int ownMaterialFor(verb::Scene& s, int kind /*1 wall, 2 floor, 3 ceiling, 4 floor zone, 5 ceiling zone*/, int wall) {
    int* idx = nullptr;
    if (kind == 1 && wall >= 0 && wall < (int)s.walls.size()) idx = &s.walls[(size_t)wall].mat;
    else if (kind == 2) idx = &s.floorMat;
    else if (kind == 3) idx = &s.ceilMat;
    else if (kind == 4 && wall >= 0 && wall < (int)s.floorZones.size()) idx = &s.floorZones[(size_t)wall].mat;
    else if (kind == 5 && wall >= 0 && wall < (int)s.ceilZones.size()) idx = &s.ceilZones[(size_t)wall].mat;
    if (!idx) return -1;
    if (*idx < 0) {  // open ceiling being edited: give it a default surface
        verb::Material m = verb::surfacePresets()[2];  // Plaster
        s.mats.push_back(m);
        *idx = (int)s.mats.size() - 1;
        return *idx;
    }
    int users = 0;
    for (auto& w : s.walls) users += w.mat == *idx;
    users += s.floorMat == *idx;
    users += s.ceilMat == *idx;
    for (auto& z : s.floorZones) users += z.mat == *idx;
    for (auto& z : s.ceilZones) users += z.mat == *idx;
    if (users > 1) {
        verb::Material m = s.mats[(size_t)*idx];
        s.mats.push_back(m);
        *idx = (int)s.mats.size() - 1;
    }
    return *idx;
}

double tlFromTau(double tau) { return tau <= 1e-6 ? 60.0 : std::min(60.0, verb::tauToTl(tau)); }

// One colour per source (listener stays red).
juce::Colour srcColour(int i) {  // starts at the accent (hue 164); hues near the listener's rose are skipped
    float h = std::fmod(164.f / 360.f + 0.137f * (float)i, 1.f);
    if (h > 0.90f && h < 0.995f) h += 0.1f;
    return juce::Colour::fromHSV(std::fmod(h, 1.f), 0.60f, 0.92f, 1.f);
}
}  // namespace

VerbEditor::VerbEditor(VerbProcessor& p) : AudioProcessorEditor(&p), proc(p) {
    setLookAndFeel(&laf);
    setSize(1160, 760);
    setResizable(true, true);
    setResizeLimits(900, 600, 2600, 1800);
    setWantsKeyboardFocus(true);
    addAndMakeVisible(navLockBtn); navLockBtn.setToggleState(proc.navigationLocked(), juce::dontSendNotification);
    navLockBtn.setTooltip("Lock map panning. Missing a surface will no longer drag the grid. Zoom and object editing remain available.");
    navLockBtn.onClick = [this] { proc.setNavigationLocked(navLockBtn.getToggleState()); panPending = panning = false; };
    addAndMakeVisible(outlinerBtn); outlinerBtn.setClickingTogglesState(true);
    outlinerBtn.setToggleState(proc.outlinerVisible(), juce::dontSendNotification);
    outlinerBtn.onClick = [this] { proc.setOutlinerVisible(outlinerBtn.getToggleState()); refreshOutliner(); resized(); repaint(); };
    addChildComponent(outliner);
    outliner.onSelect = [this](auto refs, bool groups) { setSurfaceSelection(std::move(refs), groups); };
    outliner.onFlag = [this](auto refs, int flag, bool value) {
        pushUndo(); proc.editSceneMetadata([refs, flag, value](verb::Scene& scene) {
            for (auto ref : refs) if (auto* tag = verbp::surfaceTag(scene, ref)) (flag ? tag->locked : tag->hidden) = value;
        }); refreshOutliner(); refreshSurface(); repaint();
    };
    outliner.onLink = [this](juce::String name) { linkSurfaces(name); };
    outliner.onUnlink = [this] { unlinkSurfaces(); };
    outliner.onRename = [this](auto refs, juce::String name, bool group) {
        if (group) {
            const auto scene = proc.getDisplayScene(); const auto base = name;
            auto conflicts = [&](const juce::String& candidate) {
                for (auto ref : verbp::surfaceRefs(scene)) if (verbp::surfaceTag(scene, ref)->group == candidate.toStdString()
                    && std::find(refs.begin(), refs.end(), ref) == refs.end()) return true;
                return false;
            };
            for (int suffix = 2; conflicts(name); ++suffix) name = base + " " + juce::String(suffix);
        }
        pushUndo(); proc.editSceneMetadata([refs, name, group](verb::Scene& scene) {
            for (auto ref : refs) if (auto* tag = verbp::surfaceTag(scene, ref)) (group ? tag->group : tag->name) = name.toStdString();
        }); refreshOutliner(); repaint();
    };

    // ---- header ----
    builtins = verbp::builtinRooms();
    addAndMakeVisible(roomBox);
    addAndMakeVisible(keepRoutingBtn);
    keepRoutingBtn.setToggleState(proc.keepRoutingEnabled(), juce::dontSendNotification);
    keepRoutingBtn.setTooltip("Keep current source inputs and listener output settings when loading a room. Preset positions are still applied by source order.");
    keepRoutingBtn.onClick = [this] { proc.setKeepRoutingEnabled(keepRoutingBtn.getToggleState()); };
    addAndMakeVisible(saveRoomBtn);
    addAndMakeVisible(exportBtn);
    addAndMakeVisible(exportOptsBtn);
    roomBox.setTextWhenNothingSelected("Room library ...");
    roomBox.onChange = [this] { onRoomChosen(); };
    saveRoomBtn.setTooltip("Save a shareable .verbroom preset: room, positions, source formats and inputs, output, mixer, Solo/Mute and tail quality");
    exportBtn.setTooltip("Render impulse responses (mode and stem filter via v button next to Export IR) to a folder");
    exportOptsBtn.setTooltip("Choose IR export mode and stem filter (Out 1-4)");
    saveRoomBtn.onClick = [this] { saveRoomDialog(); };
    exportBtn.onClick = [this] { exportDialog(); };
    exportOptsBtn.onClick = [this] {
        juce::PopupMenu menu;
        using Mode = verbp::ExportIrOptions::Mode;
        menu.addSectionHeader("IR Export Mode");
        menu.addItem(1, "Per point (flat)", true, exportOpts.mode == Mode::Points);
        menu.addItem(2, "Per point by stem folders (Out 1-4)", true, exportOpts.mode == Mode::PointsByStem);
        menu.addItem(3, "Per stem mix WAV (Out 1-4)", true, exportOpts.mode == Mode::StemMix);
        menu.addSeparator();
        menu.addSectionHeader("Stem Filter");
        menu.addItem(10, "All stems", true, exportOpts.stem < 0);
        for (int sb = 0; sb < VerbProcessor::kStemBusCount; ++sb)
            menu.addItem(11 + sb, "Out " + juce::String(sb + 1) + " only", true, exportOpts.stem == sb);
        menu.addSeparator();
        menu.addItem(20, "Export now...");
        juce::Component::SafePointer<VerbEditor> self(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&exportOptsBtn), [self](int res) {
            if (self == nullptr || res == 0) return;
            if (res == 1) self->exportOpts.mode = Mode::Points;
            else if (res == 2) self->exportOpts.mode = Mode::PointsByStem;
            else if (res == 3) self->exportOpts.mode = Mode::StemMix;
            else if (res == 10) self->exportOpts.stem = -1;
            else if (res >= 11 && res <= 14) self->exportOpts.stem = res - 11;
            else if (res == 20) self->exportDialog();
        });
    };
    refreshRoomBox();
    for (auto* b : {&tabObjects, &tabSurfaces, &tabMix, &tabSpace, &tabDecay, &tabEnergy}) b->getProperties().set("style", "tab");
    saveRoomBtn.getProperties().set("style", "ghost");
    exportBtn.getProperties().set("style", "primary");
    exportOptsBtn.getProperties().set("style", "ghost");
    addAndMakeVisible(statusLabel);
    statusLabel.setJustificationType(juce::Justification::topLeft);
    statusLabel.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    for (auto* b : {&tabObjects, &tabSurfaces, &tabMix, &tabSpace, &tabDecay, &tabEnergy}) {
        addAndMakeVisible(*b);
        b->setClickingTogglesState(true);
        b->setRadioGroupId(201);
    }
    tabObjects.onClick = [this] { showTab(0); };
    tabSurfaces.onClick = [this] { showTab(1); };
    tabMix.onClick = [this] { showTab(2); };
    tabDecay.onClick = [this] { showTab(4); };
    tabSpace.onClick = [this] { showTab(3); };
    tabEnergy.onClick = [this] { showTab(5); };

    // ---- canvas toolbar ----
    // tools: a vertical strip of icon buttons on the left of the map; views: a slim switcher above the map
    for (auto* b : {&toolMove, &toolBox, &toolAdd, &toolFloorZone, &toolCeilZone, &toolDelete, &toolUndo, &toolClear}) addAndMakeVisible(*b);
    toolClear.setTooltip("Clear everything: remove all walls, zones and clutter and start a room of your own (undo brings it back)");
    toolClear.onClick = [this] {
        juce::Component::SafePointer<VerbEditor> self(this);
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                         .withIconType(juce::MessageBoxIconType::NoIcon)
                                         .withTitle("Clear everything")
                                         .withMessage("Remove all walls, floor and ceiling zones and clutter? Sources, listener and air stay. You can undo this.")
                                         .withButton("Clear all")
                                         .withButton("Cancel"),
                                     [self](int result) {
                                         if (result == 1 && self != nullptr) self->clearRoom();
                                     });
    };
    for (auto* b : {&viewTop, &viewFront, &viewSide, &viewIso}) { addAndMakeVisible(*b); b->getProperties().set("style", "ghost"); b->setClickingTogglesState(true); b->setRadioGroupId(102); }
    addAndMakeVisible(autoViewBtn);
    autoViewBtn.setToggleState(true, juce::dontSendNotification);
    autoViewBtn.onClick = [this] { setAutoView(autoViewBtn.getToggleState()); };
    for (auto* b : {&toolMove, &toolBox, &toolAdd, &toolFloorZone, &toolCeilZone}) { b->setClickingTogglesState(true); b->setRadioGroupId(101); }
    viewTop.setToggleState(true, juce::dontSendNotification);
    viewTop.setTooltip("Plan view from above (x, y)");
    viewFront.setTooltip("Elevation from the front (x, height): wall heights, floor and ceiling, source and listener heights");
    viewSide.setTooltip("Elevation from the side (y, height)");
    viewIso.setTooltip("3D view: drag to orbit, wheel to zoom, double-click to reset");
    viewTop.onClick = [this] { setPlane(Plane::Top); };
    viewFront.onClick = [this] { setPlane(Plane::Front); };
    viewSide.onClick = [this] { setPlane(Plane::Side); };
    viewIso.onClick = [this] { setPlane(Plane::Iso); };
    toolMove.setToggleState(true, juce::dontSendNotification);
    toolMove.setTooltip("Select and move: click a wall, zone or object, drag corners; Shift+click adds walls to the selection");
    toolBox.setTooltip("Box select: drag a rectangle to select several walls at once (Shift adds), then edit their surfaces together");
    toolAdd.setTooltip("Draw walls: drag out a segment (snaps to corners and a 10 cm grid, Alt = free)");
    toolFloorZone.setTooltip("Floor zone: click the corners, double-click or Enter closes it, Esc cancels");
    toolCeilZone.setTooltip("Ceiling zone (its own material, or an opening): click the corners, double-click or Enter closes it");
    toolDelete.setTooltip("Delete the selected walls or zone (Del)");
    toolUndo.setTooltip("Undo (Ctrl+Z)");
    toolMove.onClick = [this] { tool = Tool::Move; zonePts.clear(); };
    toolBox.onClick = [this] { tool = Tool::BoxSelect; zonePts.clear(); if (!inPlan()) setPlane(Plane::Top); };
    toolAdd.onClick = [this] { tool = Tool::AddWall; zonePts.clear(); if (!inPlan()) setPlane(Plane::Top); };
    toolFloorZone.onClick = [this] { tool = Tool::AddFloorZone; zoneLayerCeiling = false; zonePts.clear(); if (!inPlan()) setPlane(Plane::Top); };
    toolCeilZone.onClick = [this] { tool = Tool::AddCeilZone; zoneLayerCeiling = true; zonePts.clear(); if (!inPlan()) setPlane(Plane::Top); };
    toolDelete.onClick = [this] { deleteSelectedWall(); };
    toolUndo.onClick = [this] { undo(); };

    // ---- objects tab ----
    addAndMakeVisible(selLabel);
    selLabel.setFont(juce::FontOptions(16.f, juce::Font::bold));
    static const char* names[4] = {"X (m)", "Y (m)", "Z (m)", "Azimuth"};
    for (int k = 0; k < 4; ++k) {
        addAndMakeVisible(sliders[(size_t)k]);
        addAndMakeVisible(sliderLabels[(size_t)k]);
        sliderLabels[(size_t)k].setText(names[k], juce::dontSendNotification);
        sliders[(size_t)k].setSliderStyle(juce::Slider::LinearHorizontal);
        sliders[(size_t)k].setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 20);
        sliders[(size_t)k].setNumDecimalPlacesToDisplay(2);
        // plain sliders (not attachments): the range follows the room, the parameter keeps its fixed range
        sliders[(size_t)k].onValueChange = [this, k] {
            if (!updatingUI) setParam(verbp::paramId(selected, k), sliders[(size_t)k].getValue());
        };
        sliders[(size_t)k].onDragStart = [this, k] {
            if (auto* pr = proc.apvts.getParameter(verbp::paramId(selected, k))) pr->beginChangeGesture();
        };
        sliders[(size_t)k].onDragEnd = [this, k] {
            if (auto* pr = proc.apvts.getParameter(verbp::paramId(selected, k))) pr->endChangeGesture();
        };
    }
    for (auto* c : std::initializer_list<juce::Component*>{&pathShapeBox, &pathRadiusSlider, &pathApplyBtn, &pathEndlessBtn,
                                                           &pathWanderBtn, &pathWanderAmpSlider, &pathWanderReseedBtn})
        addAndMakeVisible(*c);
    static const char* kClassicShapes[8] = {"Circle", "Ellipse", "Figure-8", "Square", "Rectangle", "Triangle", "Star", "Spiral"};
    for (int i = 0; i < 8; ++i) pathShapeBox.addItem(kClassicShapes[i], i + 1);
    pathShapeBox.setSelectedId(1, juce::dontSendNotification);
    pathShapeBox.setTooltip("Path shape template");
    pathRadiusSlider.setSliderStyle(juce::Slider::LinearBar);
    pathRadiusSlider.setRange(0.2, 50.0, 0.1);
    pathRadiusSlider.setValue(2.0, juce::dontSendNotification);
    pathRadiusSlider.setTextValueSuffix(" m");
    pathRadiusSlider.setNumDecimalPlacesToDisplay(1);
    pathRadiusSlider.setTooltip("Path shape radius / size (m)");
    pathApplyBtn.setTooltip("Generate closed path shape for the selected object");
    pathApplyBtn.onClick = [this] { applyClassicPathShape(); };
    pathEndlessBtn.setTooltip("Endless loop (circulate at constant speed without lap count)");
    pathEndlessBtn.onClick = [this] {
        if (updatingUI) return;
        const auto cur = proc.getMovementPath(selected);
        if (cur.points.size() < 2) return;
        const bool on = pathEndlessBtn.getToggleState();
        auto* cmdObj = new juce::DynamicObject();
        cmdObj->setProperty("op", "path.setFlags");
        cmdObj->setProperty("object", selected);
        if (on) cmdObj->setProperty("closed", true);
        cmdObj->setProperty("endless", on);
        proc.getEditorSession().run(juce::var(cmdObj));
        syncClassicPathControls();
        repaint();
    };
    auto sendClassicWander = [this](bool enabled, double ampH, uint32_t seed) {
        const auto cur = proc.getMovementPath(selected);
        if (cur.points.size() < 2) return;
        auto* wObj = new juce::DynamicObject();
        wObj->setProperty("enabled", enabled);
        wObj->setProperty("ampHorizM", std::clamp(ampH, 0.0, verbp::kMaxPathWanderHorizM));
        wObj->setProperty("ampVertM", std::clamp(ampH * 0.5, 0.0, verbp::kMaxPathWanderVertM));
        wObj->setProperty("rateHz", cur.wander.rateHz);
        wObj->setProperty("smoothness", cur.wander.smoothness);
        wObj->setProperty("pinEnds", cur.wander.pinEnds);
        wObj->setProperty("horizOnly", cur.wander.horizOnly);
        wObj->setProperty("seed", (int)std::clamp<uint32_t>(seed, 1u, 999999u));
        auto* cmdObj = new juce::DynamicObject();
        cmdObj->setProperty("op", "path.setWander");
        cmdObj->setProperty("object", selected);
        cmdObj->setProperty("wander", juce::var(wObj));
        proc.getEditorSession().run(juce::var(cmdObj));
        syncClassicPathControls();
        repaint();
    };
    pathWanderBtn.setTooltip("Path wander (smooth transverse deviation in Creative mode)");
    pathWanderBtn.onClick = [this, sendClassicWander] {
        if (updatingUI) return;
        const auto cur = proc.getMovementPath(selected);
        sendClassicWander(pathWanderBtn.getToggleState(), pathWanderAmpSlider.getValue(), cur.wander.seed);
    };
    pathWanderAmpSlider.setSliderStyle(juce::Slider::LinearBar);
    pathWanderAmpSlider.setRange(0.0, 5.0, 0.05);
    pathWanderAmpSlider.setValue(0.5, juce::dontSendNotification);
    pathWanderAmpSlider.setTextValueSuffix(" m");
    pathWanderAmpSlider.setNumDecimalPlacesToDisplay(2);
    pathWanderAmpSlider.setTooltip("Path wander amplitude (m, vertical = 50%, Creative mode)");
    pathWanderAmpSlider.onValueChange = [this, sendClassicWander] {
        if (updatingUI) return;
        const auto cur = proc.getMovementPath(selected);
        sendClassicWander(pathWanderBtn.getToggleState(), pathWanderAmpSlider.getValue(), cur.wander.seed);
    };
    pathWanderReseedBtn.setTooltip("Generate a new deterministic seed for path wander");
    pathWanderReseedBtn.onClick = [this, sendClassicWander] {
        const auto cur = proc.getMovementPath(selected);
        if (cur.points.size() < 2) return;
        uint32_t nextSeed = 1u + ((cur.wander.seed * 1664525u + 1013904223u) % 999998u);
        if (nextSeed == cur.wander.seed) nextSeed = (cur.wander.seed % 999999u) + 1u;
        sendClassicWander(pathWanderBtn.getToggleState(), pathWanderAmpSlider.getValue(), nextSeed);
    };

    // ---- sources (objects tab) ----
    for (auto* c : std::initializer_list<juce::Component*>{&sourceBox, &addSourceBtn, &removeSourceBtn, &nameEdit, &nameLabel, &formatLabel, &firstInLabel,
                                                           &chLabel, &infoLabel, &srcGainLabel, &formatBox, &firstInBox, &chBox, &sumToggle, &srcGainSlider})
        addAndMakeVisible(*c);
    setupRow(spreadRow, "Spread radius", 0, 10, 0.05, " m");
    setupRow(patternRow, "Directivity", 0, 1, 0.01, "");  // 0 omni, 0.5 cardioid, 1 figure-8
    patternRow.label.setTooltip("0 = omni, 0.5 = cardioid, 1 = figure-8; the source faces its azimuth");
    patternRow.slider.onValueChange = [this] {
        if (updatingUI || !uiIsSource) return;
        proc.setSourcePattern(selected, patternRow.slider.getValue());
        if (selected < (int)cfgCache.size()) cfgCache[(size_t)selected].pattern = patternRow.slider.getValue();
    };
    nameLabel.setText("Name", juce::dontSendNotification);
    formatLabel.setText("Format", juce::dontSendNotification);
    firstInLabel.setText("First input channel", juce::dontSendNotification);
    chLabel.setText("Channels", juce::dontSendNotification);
    srcGainLabel.setText("Source gain (dB)", juce::dontSendNotification);
    infoLabel.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    infoLabel.setJustificationType(juce::Justification::topLeft);
    for (size_t i = 0; i < verbp::sourceFormats().size(); ++i) formatBox.addItem(verbp::sourceFormats()[i].name, (int)i + 1);
    for (int ch = 1; ch <= verbp::kMaxInputChannels; ++ch) firstInBox.addItem(juce::String(ch), ch);
    for (int n = 2; n <= 16; ++n) chBox.addItem(juce::String(n), n);
    srcGainSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    srcGainSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 20);
    sourceBox.onChange = [this] {
        if (updatingUI) return;
        const int id = sourceBox.getSelectedId();
        selectObject(id == 1000 ? verbp::kListener : id - 1);
    };
    addSourceBtn.onClick = [this] {
        const int i = proc.addSource();
        if (i >= 0) { cfgCache = proc.getSources(); selectObject(i); }
    };
    removeSourceBtn.onClick = [this] {
        if (selected == verbp::kListener) return;
        const int idx = selected;
        proc.removeSource(idx);
        cfgCache = proc.getSources();
        selectObject(std::max(0, std::min(idx, (int)cfgCache.size() - 1)));
    };
    nameEdit.onReturnKey = nameEdit.onFocusLost = [this] {
        const std::string t = nameEdit.getText().toStdString();
        if (!uiIsSource || selected >= (int)cfgCache.size() || cfgCache[(size_t)selected].name == t) return;
        editSource([t](verbp::SourceCfg& c) { c.name = t; });
    };
    formatBox.onChange = [this] {
        if (updatingUI) return;
        const int f = formatBox.getSelectedId() - 1;
        editSource([f](verbp::SourceCfg& c) {
            c.format = f;
            const int fixed = verbp::sourceFormats()[(size_t)f].channels;
            c.channels = fixed > 0 ? fixed : std::max(2, c.channels);
            if (c.effectiveChannels() == 1) { c.sum = false; c.freePoints = false; }
            if (c.freePoints) verbp::freezeLayout(c);
        });
    };
    chBox.onChange = [this] {
        if (updatingUI) return;
        const int n = chBox.getSelectedId();
        editSource([n](verbp::SourceCfg& c) { c.channels = n; });
    };
    firstInBox.onChange = [this] {
        if (updatingUI) return;
        const int ch = firstInBox.getSelectedId() - 1;
        editSource([ch](verbp::SourceCfg& c) { c.firstIn = ch; });
    };
    sumToggle.onClick = [this] {
        const bool on = sumToggle.getToggleState();
        editSource([on](verbp::SourceCfg& c) { c.sum = on; });
    };
    spreadRow.slider.onValueChange = [this] {
        if (updatingUI || !uiIsSource) return;
        proc.setSourceSpread(selected, spreadRow.slider.getValue());
        if (selected < (int)cfgCache.size()) cfgCache[(size_t)selected].spread = spreadRow.slider.getValue();
    };

    // ---- surfaces tab ----
    addAndMakeVisible(surfTitle);
    surfTitle.setFont(juce::FontOptions(15.f, juce::Font::bold));
    surfTitle.setColour(juce::Label::textColourId, skin::text);
    addAndMakeVisible(selFloor);
    addAndMakeVisible(selCeiling);
    selFloor.onClick = [this] { selectSurface(SelKind::Floor, -1); };
    selCeiling.onClick = [this] { selectSurface(SelKind::Ceiling, -1); };
    addAndMakeVisible(presetBox);
    addAndMakeVisible(presetLabel);
    presetLabel.setText("Preset (copies into this surface)", juce::dontSendNotification);
    {   // presets grouped by class
        const auto& pr = verb::surfacePresets();
        const auto& cl = verb::surfaceClasses();
        for (int c = 0; c < verb::SC_Custom; ++c) {
            presetBox.addSectionHeading(cl[(size_t)c].name);
            for (size_t i = 0; i < pr.size(); ++i)
                if (pr[i].cls == c) presetBox.addItem(juce::String(pr[i].name).replaceCharacter('_', ' '), (int)i + 1);
        }
        presetBox.addSeparator();
        presetBox.addItem("Custom", 1000);
    }
    presetBox.onChange = [this] {
        if (updatingUI) return;
        const int id = presetBox.getSelectedId();
        const auto& pr = verb::surfacePresets();
        if (id < 1 || id > (int)pr.size()) return;
        pushUndo();
        const verb::Material preset = pr[(size_t)id - 1];
        editSurface([preset](verb::Material& m) { m = preset; });
    };
    addAndMakeVisible(openSky);
    openSky.onClick = [this] {
        if (updatingUI) return;
        pushUndo();
        const bool open = openSky.getToggleState();
        const bool zone = selKind == SelKind::CeilZone;
        const int zi = selWall;
        proc.editScene([open, zone, zi](verb::Scene& s) {
            int* mat = &s.ceilMat;
            if (zone) {
                if (zi < 0 || zi >= (int)s.ceilZones.size()) return;
                mat = &s.ceilZones[(size_t)zi].mat;
            }
            if (open) *mat = -1;
            else if (*mat < 0) { s.mats.push_back(verb::surfacePresets()[2]); *mat = (int)s.mats.size() - 1; }
        });
    };
    static const char* bandNames[7] = {"125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "4 kHz", "8 kHz"};
    for (int b = 0; b < 7; ++b) {
        setupRow(absRows[(size_t)b], juce::String("Absorb ") + bandNames[b], 0, 100, 1, " %");
        absRows[(size_t)b].slider.onValueChange = [this, b] {
            if (updatingUI) return;
            const double v = absRows[(size_t)b].slider.getValue() / 100.0;
            editSurface([b, v](verb::Material& m) { m.name = "Custom"; m.alpha[(size_t)b] = v; });
        };
    }
    setupRow(scRows[0], "Scatter LF", 0, 90, 1, " %");
    setupRow(scRows[1], "Scatter HF", 0, 90, 1, " %");
    scRows[0].slider.onValueChange = [this] {
        if (updatingUI) return;
        const double v = scRows[0].slider.getValue() / 100.0;
        editSurface([v](verb::Material& m) { m.name = "Custom"; if (m.scatterHf < 0) m.scatterHf = m.scatter; m.scatter = v; });
    };
    scRows[1].slider.onValueChange = [this] {
        if (updatingUI) return;
        const double v = scRows[1].slider.getValue() / 100.0;
        editSurface([v](verb::Material& m) { m.name = "Custom"; m.scatterHf = v; });
    };
    // one master control for how much sound gets through this surface (0 % = opaque, 100 % = open); the three
    // band rows below stay available for a frequency-dependent loss
    setupRow(passRow, "Sound passes", 0, 100, 1, " %");
    passRow.slider.onValueChange = [this] {
        if (updatingUI) return;
        const double p = passRow.slider.getValue() / 100.0;
        editSurface([p](verb::Material& m) {
            m.name = "Custom";
            for (int b = 0; b < 7; ++b) m.tau[(size_t)b] = p <= 0.005 ? 0.0 : verb::tlToTau((1.0 - p) * 60.0);
        });
    };
    static const char* tlNames[3] = {"Pass-through LF", "Pass-through MF", "Pass-through HF"};
    static const int tlFirst[3] = {0, 2, 4}, tlLast[3] = {1, 3, 6};
    for (int i = 0; i < 3; ++i) {
        setupRow(tlRows[(size_t)i], tlNames[i], 0, 60, 0.5, "");
        tlRows[(size_t)i].slider.textFromValueFunction = [](double v) {  // 0 dB = open, maximum = no sound gets through
            return v >= 59.9 ? juce::String("opaque") : juce::String(v, 1) + " dB TL";
        };
        tlRows[(size_t)i].slider.valueFromTextFunction = [](const juce::String& t) { return t.containsIgnoreCase("opaque") ? 60.0 : t.getDoubleValue(); };
        tlRows[(size_t)i].slider.onValueChange = [this, i] {
            if (updatingUI) return;
            const double v = tlRows[(size_t)i].slider.getValue();
            editSurface([i, v](verb::Material& m) {
                m.name = "Custom";
                for (int b = tlFirst[i]; b <= tlLast[i]; ++b) m.tau[(size_t)b] = v >= 59.9 ? 0.0 : verb::tlToTau(v);  // 60 dB = opaque
            });
        };
    }
    setupRow(heightRow, "Ceiling height", 1, 30, 0.05, " m");
    heightRow.slider.onValueChange = [this] {
        if (updatingUI) return;
        const double v = heightRow.slider.getValue();
        proc.editScene([v](verb::Scene& s) { s.height = v; });
    };
    // one undo step per slider gesture
    for (auto& r : absRows) r.slider.onDragStart = [this] { pushUndo(); };
    for (auto& r : scRows) r.slider.onDragStart = [this] { pushUndo(); };
    for (auto& r : tlRows) r.slider.onDragStart = [this] { pushUndo(); };
    passRow.slider.onDragStart = [this] { pushUndo(); };
    heightRow.slider.onDragStart = [this] { pushUndo(); };

    // ---- free channel points ----
    addAndMakeVisible(freeToggle);
    freeToggle.onClick = [this] {
        const bool on = freeToggle.getToggleState();
        editSource([on](verbp::SourceCfg& c) {
            c.freePoints = on;
            if (on) verbp::freezeLayout(c);  // start from the current circle: nothing jumps
        });
    };

    // ---- surfaces: class and scale ----
    for (auto* c : std::initializer_list<juce::Component*>{&classBox, &classLabel, &scaleRoomBtn, &scaleObjects}) addAndMakeVisible(*c);
    classLabel.setText("Class (colour on the map)", juce::dontSendNotification);
    for (int c = 0; c <= verb::SC_Custom; ++c) classBox.addItem(verb::surfaceClasses()[(size_t)c].name, c + 1);
    classBox.onChange = [this] {
        if (updatingUI) return;
        const int cls = classBox.getSelectedId() - 1;
        pushUndo();
        editSurface([cls](verb::Material& m) { m.cls = cls; });
    };
    setupRow(wallBotRow, "Wall bottom", 0, 30, 0.05, " m");
    setupRow(wallTopRow, "Wall top", 0.1, 30, 0.05, "");
    wallTopRow.slider.textFromValueFunction = [this](double v) {  // the top at the ceiling means a full-height wall
        return (v >= wallTopRow.slider.getMaximum() - 1e-6 ? juce::String("full height") : juce::String(v, 2) + " m");
    };
    wallTopRow.slider.valueFromTextFunction = [this](const juce::String& t) { return t.containsIgnoreCase("full") ? wallTopRow.slider.getMaximum() : t.getDoubleValue(); };
    wallBotRow.slider.onValueChange = [this] {
        if (updatingUI || selKind != SelKind::Wall) return;
        std::vector<int> wis = selWalls;
        if (wis.empty()) wis.push_back(selWall);
        const double v = wallBotRow.slider.getValue();
        proc.editScene([wis, v](verb::Scene& s) {
            for (int wi : wis) {
                if (wi < 0 || wi >= (int)s.walls.size()) continue;
                auto& w = s.walls[(size_t)wi];
                w.z0 = std::max(0.0, std::min(v, std::min(w.z1, s.height) - 0.05));
            }
        });
    };
    wallTopRow.slider.onValueChange = [this] {
        if (updatingUI || selKind != SelKind::Wall) return;
        std::vector<int> wis = selWalls;
        if (wis.empty()) wis.push_back(selWall);
        const double v = wallTopRow.slider.getValue(), vmax = wallTopRow.slider.getMaximum();
        proc.editScene([wis, v, vmax](verb::Scene& s) {
            for (int wi : wis) {
                if (wi < 0 || wi >= (int)s.walls.size()) continue;
                auto& w = s.walls[(size_t)wi];
                w.z1 = v >= vmax - 1e-6 ? 1e9 : std::max(v, w.z0 + 0.05);
            }
        });
    };
    setupRow(zoneZRow, "Plate height", 0, 30, 0.05, "");
    zoneZRow.slider.textFromValueFunction = [](double v) { return v <= 1e-6 ? juce::String("none (patch)") : juce::String(v, 2) + " m"; };
    zoneZRow.slider.valueFromTextFunction = [](const juce::String& t) { return t.containsIgnoreCase("none") ? 0.0 : t.getDoubleValue(); };
    zoneZRow.slider.onValueChange = [this] {
        if (updatingUI || (selKind != SelKind::FloorZone && selKind != SelKind::CeilZone)) return;
        const bool ceiling = selKind == SelKind::CeilZone;
        const int zi = selWall;
        const double v = zoneZRow.slider.getValue();
        proc.editScene([ceiling, zi, v](verb::Scene& s) {
            auto& list = ceiling ? s.ceilZones : s.floorZones;
            if (zi < 0 || zi >= (int)list.size()) return;
            list[(size_t)zi].z = v <= 1e-6 ? -1.0 : v;
        });
    };
    zoneZRow.slider.onDragStart = [this] { pushUndo(); };
    wallBotRow.slider.onDragStart = [this] { pushUndo(); };
    wallTopRow.slider.onDragStart = [this] { pushUndo(); };
    setupRow(scaleRow, "Scale factor", 0.25, 4.0, 0.01, " x");
    scaleRow.slider.setValue(1.0, juce::dontSendNotification);
    scaleRow.slider.setSkewFactorFromMidPoint(1.0);
    scaleObjects.setToggleState(true, juce::dontSendNotification);
    scaleRoomBtn.onClick = [this] {
        pushUndo();
        proc.scaleRoom(scaleRow.slider.getValue(), scaleObjects.getToggleState());
        updatingUI = true; scaleRow.slider.setValue(1.0, juce::dontSendNotification); updatingUI = false;
    };

    // ---- space tab: air and clutter ----
    for (auto* c : std::initializer_list<juce::Component*>{&clutterMatBox, &clutterMatLabel, &seedSlider, &seedLabel, &airInfo, &clutterInfo, &randomizeBtn, &showClutter, &showMeters, &versionLabel}) addAndMakeVisible(*c);
    clutterMatLabel.setText("Clutter material", juce::dontSendNotification);
    clutterMatBox.onChange = [this] {
        if (updatingUI) return;
        const int idx = clutterMatBox.getSelectedId() - 1;
        if (idx >= 0 && idx < (int)clutterMatNames.size()) {
            const std::string chosen = clutterMatNames[(size_t)idx];
            editClutter([chosen](verb::ClutterCfg& c) { c.material = chosen; });
        }
    };
    setupRow(tempRow, "Temperature", -20, 45, 0.5, " C");
    setupRow(humRow, "Humidity", 5, 100, 1, " %");
    setupRow(cntRow, "Clutter objects", 0, 100, 1, "");
    setupRow(minLenRow, "Min length", 0.1, 3.0, 0.05, " m");
    setupRow(maxLenRow, "Max length", 0.2, 5.0, 0.05, " m");
    setupRow(tlMinRow, "Min pass loss", 0, 30, 0.5, " dB");
    setupRow(tlMaxRow, "Max pass loss", 0, 40, 0.5, " dB");
    setupRow(hMinRow, "Object min height", 0.1, 20.0, 0.1, " m");
    setupRow(hMaxRow, "Object max height", 0.2, 25.0, 0.1, " m");
    hMinRow.slider.onValueChange = [this] { if (!updatingUI) { const double v = hMinRow.slider.getValue(); editClutter([v](verb::ClutterCfg& c) { c.hMin = v; c.hMax = std::max(c.hMax, v); }); } };
    hMaxRow.slider.onValueChange = [this] { if (!updatingUI) { const double v = hMaxRow.slider.getValue(); editClutter([v](verb::ClutterCfg& c) { c.hMax = v; c.hMin = std::min(c.hMin, v); }); } };
    seedLabel.setText("Seed", juce::dontSendNotification);
    seedSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    seedSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 78, 20);
    seedSlider.setRange(1, 9999, 1);
    airInfo.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    clutterInfo.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    clutterInfo.setJustificationType(juce::Justification::topLeft);
    clutterInfo.setText("Clutter = seeded random half-obstacles (furniture, objects) that absorb a little, let part of the sound through and scatter strongly: "
                        "they fill the space so it does not answer like an empty box.", juce::dontSendNotification);
    tempRow.slider.onValueChange = [this] { if (!updatingUI) proc.editScene([v = tempRow.slider.getValue()](verb::Scene& s) { s.tempC = v; }); };
    humRow.slider.onValueChange = [this] { if (!updatingUI) proc.editScene([v = humRow.slider.getValue()](verb::Scene& s) { s.humidity = v; }); };
    cntRow.slider.onValueChange = [this] { if (!updatingUI) { const int v = (int)cntRow.slider.getValue(); editClutter([v](verb::ClutterCfg& c) { c.count = v; }); } };
    minLenRow.slider.onValueChange = [this] { if (!updatingUI) { const double v = minLenRow.slider.getValue(); editClutter([v](verb::ClutterCfg& c) { c.minLen = v; c.maxLen = std::max(c.maxLen, v); }); } };
    maxLenRow.slider.onValueChange = [this] { if (!updatingUI) { const double v = maxLenRow.slider.getValue(); editClutter([v](verb::ClutterCfg& c) { c.maxLen = v; c.minLen = std::min(c.minLen, v); }); } };
    tlMinRow.slider.onValueChange = [this] { if (!updatingUI) { const double v = tlMinRow.slider.getValue(); editClutter([v](verb::ClutterCfg& c) { c.tlMin = v; c.tlMax = std::max(c.tlMax, v); }); } };
    tlMaxRow.slider.onValueChange = [this] { if (!updatingUI) { const double v = tlMaxRow.slider.getValue(); editClutter([v](verb::ClutterCfg& c) { c.tlMax = v; c.tlMin = std::min(c.tlMin, v); }); } };
    // the seed drives both the clutter layout and the roughness of the surfaces
    seedSlider.onValueChange = [this] { if (!updatingUI) { const int v = (int)seedSlider.getValue(); proc.editScene([v](verb::Scene& s) { s.clutter.seed = v; s.roughSeed = v; }); } };
    randomizeBtn.onClick = [this] {
        const int v = 1 + (int)(juce::Random::getSystemRandom().nextInt(9999));
        proc.editScene([v](verb::Scene& s) { s.clutter.seed = v; s.roughSeed = v; });
    };
    setupRow(roughRow, "Roughness", 0, 100, 1, " %");
    roughRow.slider.onValueChange = [this] { if (!updatingUI) proc.editScene([v = roughRow.slider.getValue() / 100.0](verb::Scene& s) { s.roughness = v; }); };
    addAndMakeVisible(diffToggle);
    zoneListPanel.getZones = [this] { return proc.getTriggerZones(); };
    zoneListPanel.setZones = [this](const std::vector<verbp::TriggerZone>& z) { return proc.setTriggerZones(z); };
    addChildComponent(zoneListPanel);
    // 0.6 echo portals: selector + type badge + Enabled + Level (shown on the Space page only; see showTab / resized)
    portalLabel.setText("Portal", juce::dontSendNotification);
    portalTypeLabel.setText("FX", juce::dontSendNotification);
    portalTypeLabel.setJustificationType(juce::Justification::centred);
    portalTypeLabel.setTooltip("FX portal modules");
    portalBox.setTooltip("Echo portals of this room. Place and shape them in the WebView editor; Enabled and Level are editable here.");
    setupRow(portalLevelRow, "Level (dB)", -36.0, 12.0, 0.1, " dB");
    portalLevelRow.slider.setNumDecimalPlacesToDisplay(1);
    portalLevelRow.slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 20);
    for (auto* c : std::initializer_list<juce::Component*>{&portalLabel, &portalTypeLabel, &portalBox, &portalEnabled, &portalLevelRow.label, &portalLevelRow.slider}) { addChildComponent(*c); c->setVisible(false); }
    portalBox.onChange = [this] {
        if (updatingUI) return;
        const int idx = portalBox.getSelectedId() - 1;
        if (idx >= 0 && idx < (int)portalIds.size()) selectedPortalId = portalIds[(size_t)idx];
        refreshPortals();
    };
    portalEnabled.onClick = [this] { if (!updatingUI) editSelectedPortal([on = portalEnabled.getToggleState()](verb::Portal& p) { p.enabled = on; }); };
    portalLevelRow.slider.onValueChange = [this] { if (!updatingUI) editSelectedPortal([v = portalLevelRow.slider.getValue()](verb::Portal& p) { p.levelDb = v; }); };
    diffToggle.onClick = [this] { if (!updatingUI) proc.editScene([on = diffToggle.getToggleState()](verb::Scene& s) { s.diffraction = on; }); };
    showClutter.setToggleState(true, juce::dontSendNotification);
    showClutter.onClick = [this] { repaint(); };
    {
        static const char* names[4] = {"Walls", "Floors", "Ceilings", "Plates"};
        for (int i = 0; i < 4; ++i) {
            layerBtn[i].setButtonText(names[i]);
            layerBtn[i].getProperties().set("style", "ghost");
            layerBtn[i].setTooltip("Click: shown -> locked (clicks pass through it) -> hidden");
            layerBtn[i].onClick = [this, i] {
                proc.setLayerMode(i, (proc.getLayerModes()[(size_t)i] + 1) % 3);  // the processor owns the masks: they outlive this window
                syncLayers();
            };
            addAndMakeVisible(layerBtn[i]);
        }
        for (auto* b : {&frameAllBtn, &frameSelBtn}) {
            b->getProperties().set("style", "ghost");
            addAndMakeVisible(*b);
        }
        frameAllBtn.setTooltip("Fit the whole scene in the view (F)");
        frameSelBtn.setTooltip("Fit the selected object or surfaces (Shift+F)");
        frameAllBtn.onClick = [this] { setup3D(proc.getDisplayScene()); frameAll3D(); };
        frameSelBtn.onClick = [this] { setup3D(proc.getDisplayScene()); frameSelection3D(); };
        layerMode = proc.getLayerModes();
        updateLayerButtons();
    }
    {
      #ifdef JucePlugin_VersionString
        const juce::String ver = JucePlugin_VersionString;
      #else
        const juce::String ver = "dev";
      #endif
        versionLabel.setText("Verb Room " + ver + ", built " + juce::String(__DATE__) + " " + juce::String(__TIME__), juce::dontSendNotification);
        versionLabel.setColour(juce::Label::textColourId, skin::textDim);
        versionLabel.setFont(juce::Font(juce::FontOptions(11.f)));
    }
    showMeters.setToggleState(proc.inputMetersEnabled(), juce::dontSendNotification);
    showMeters.onClick = [this] { proc.setInputMetersEnabled(showMeters.getToggleState()); repaint(); };
    showMic.onClick = [this] { repaint(); };
    addAndMakeVisible(showMic);

    // ---- tail quality and diagnostics ----
    addAndMakeVisible(sourceMixer);
    addAndMakeVisible(decayView);
    addChildComponent(energyView); addChildComponent(energyView.controlsPanel());
    for (auto* c : std::initializer_list<juce::Component*>{&qualityBox, &qualityLabel, &cpuModeBox, &cpuModeLabel, &qualityInfo, &adaptiveTail}) addAndMakeVisible(*c);
    setupRow(rayRow, "Base rays", 8000, 384000, 1000, "");
    qualityLabel.setText("Tail quality", juce::dontSendNotification);
    qualityBox.addItem("Preview (12k)", 1); qualityBox.addItem("Mix (48k)", 2);
    qualityBox.addItem("Render (192k)", 3); qualityBox.addItem("Custom", 4);
    qualityBox.onChange = [this] {
        if (updatingUI || qualityBox.getSelectedId() == 4) return;
        auto settings = proc.getTailSettings();
        const int budgets[] = {12000, 48000, 192000};
        settings.rays = budgets[qualityBox.getSelectedId() - 1];
        proc.setTailSettings(settings); refreshTailSettings();
    };
    cpuModeLabel.setText("CPU Mode", juce::dontSendNotification);
    cpuModeBox.addItem("Full", 1);
    cpuModeBox.addItem("Eco 1", 2);
    cpuModeBox.addItem("Eco 2", 3);
    cpuModeBox.setComponentID("cpu-mode");
    cpuModeBox.setTooltip("Eco lowers CPU use by dropping the weakest early reflections (Eco 1: \xe2\x89\x88" "15\xe2\x80\x93" "20 % less CPU, Eco 2: slightly more); sound change is very small. Use on slower computers.");
    cpuModeBox.onChange = [this] {
        if (updatingUI) return;
        if (const int id = cpuModeBox.getSelectedId(); id > 0)
            proc.setEcoMode(static_cast<verbp::EcoMode>(id - 1));
    };
    auto commitRays = [this] {
        if (updatingUI) return;
        auto settings = proc.getTailSettings(); settings.rays = (int)rayRow.slider.getValue();
        proc.setTailSettings(settings); refreshTailSettings();
    };
    rayRow.slider.onDragEnd = commitRays;
    rayRow.slider.onValueChange = [this, commitRays] { if (!rayRow.slider.isMouseButtonDown()) commitRays(); };
    rayRow.slider.setTooltip("Base ray budget: shared across sources for a shared tail; per source otherwise and during IR export. Minimum 1500 rays per source in shared mode. Higher values take longer to load.");
    adaptiveTail.setTooltip("Increase the budget only when significant tail energy has too few effective ray contributions, up to four times the base. All tracing runs in the background.");
    adaptiveTail.onClick = [this] {
        auto settings = proc.getTailSettings(); settings.adaptive = adaptiveTail.getToggleState(); proc.setTailSettings(settings);
    };
    qualityInfo.setJustificationType(juce::Justification::topLeft);
    qualityInfo.setColour(juce::Label::textColourId, skin::textDim);
    qualityInfo.setFont(juce::Font(juce::FontOptions(12.f)));
    refreshTailSettings();

    modeBox.addItem("Physical",1); modeBox.addItem("Creative",2);
    addAndMakeVisible(modeBox);
    modeAttachment = std::make_unique<juce::ComboBoxParameterAttachment>(*proc.apvts.getParameter("mode"),modeBox);
    modeBox.onChange = [this] { refreshCreativeControls(); };
    addAndMakeVisible(motionButton);
    addAndMakeVisible(motionStatus);
    motionButton.setTooltip("Experimental. The tail follows moving objects without waiting for Bake. Best in single rooms; large multi-room scenes are less accurate. Baked tables are bypassed while Motion is on.");
    motionButton.onClick = [this] { proc.setMotionTailEnabled(motionButton.getToggleState()); };
    addAndMakeVisible(absorptionSlider); addAndMakeVisible(absorptionLabel);
    absorptionLabel.setText("Absorption",juce::dontSendNotification);
    absorptionSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    absorptionSlider.setTextBoxStyle(juce::Slider::TextBoxRight,false,60,20);
    absorptionSlider.setTooltip("Scale every surface's absorption while preserving transmission and original materials. Available in both modes.");
    absorptionAttachment = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter("absorption"),absorptionSlider);
    const char* decayNames[] = {"Decay Low", "Decay Mid", "Decay High"};
    const char* decayIds[] = {"decayLow", "decayMid", "decayHigh"};
    for (int g=0;g<3;++g) {
        addAndMakeVisible(decaySliders[g]); addAndMakeVisible(decayLabels[g]);
        decayLabels[g].setText(decayNames[g],juce::dontSendNotification);
        decaySliders[g].setSliderStyle(juce::Slider::LinearHorizontal);
        decaySliders[g].setTextBoxStyle(juce::Slider::TextBoxRight,false,60,20);
        decayAttachments[g] = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter(decayIds[g]),decaySliders[g]);
    }
    for (auto* c : std::initializer_list<juce::Component*>{&targetInput,&targetApply,&targetCancel,&targetLabel,&targetResult}) addAndMakeVisible(*c);
    targetLabel.setText("RT60 target (s)",juce::dontSendNotification);
    targetInput.setInputRestrictions(8,"0123456789."); targetInput.setText("1.5");
    targetInput.setTooltip("Physical mid-band RT60 (500 Hz to 2 kHz). The assistant changes absorption; Creative decay multipliers remain separate.");
    targetApply.onClick = [this] { proc.startTargetRT60(targetInput.getText().getDoubleValue()); };
    targetCancel.onClick = [this] { proc.cancelTargetRT60(); };
    // ---- mix tab ----
    for (auto* c : std::initializer_list<juce::Component*>{&gainSlider, &earlySlider, &diffSlider, &dopplerSlider, &mixSlider, &tailSlider, &gainLabel, &earlyLabel, &diffLabel,
                                                           &dopplerLabel, &mixLabel, &tailLabel, &layoutBox, &layoutLabel, &micBox, &micLabel, &outInfoLabel,
                                                           &ambisonicsNormBox, &ambisonicsNormLabel, &ambisonicsLevelBox, &ambisonicsLevelLabel})
        addAndMakeVisible(*c);
    for (auto* s : {&gainSlider, &earlySlider, &diffSlider, &dopplerSlider, &mixSlider, &tailSlider}) {
        s->setSliderStyle(juce::Slider::LinearHorizontal);
        s->setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 20);
    }
    gainLabel.setText("Output gain (dB)", juce::dontSendNotification);
    earlyLabel.setText("Early reflections (dB)  - lower = less comb/flanger", juce::dontSendNotification);
    diffLabel.setText("Early diffusion  - higher = less flanger/phaser", juce::dontSendNotification);
    mixLabel.setText("Dry / wet: positioned direct + reverb; off = raw input bypass", juce::dontSendNotification);
    mixAttachment = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter("mix"), mixSlider);
    addAndMakeVisible(positionedDry);
    positionedDry.setTooltip("Keep the direct sound's position, distance, propagation delay and microphone cues. Dry/Wet scales reflections and tail without duplicating the direct sound. Off = original input-channel bypass.");
    positionedDryAttachment = std::make_unique<juce::ButtonParameterAttachment>(*proc.apvts.getParameter("spatialDry"), positionedDry);
    mixSlider.textFromValueFunction = [](double v) { return juce::String((int)std::lround(v)) + " %"; };
    mixSlider.valueFromTextFunction = [](const juce::String& t) { return t.getDoubleValue(); };
    mixSlider.updateText();
    tailLabel.setText("Tail level (dB)  - the late reverberation alone; the direct sound and early reflections stay", juce::dontSendNotification);
    tailAttachment = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter("tail"), tailSlider);
    tailSlider.textFromValueFunction = [](double v) { return (v > 0 ? "+" : "") + juce::String(v, 1) + " dB"; };
    tailSlider.valueFromTextFunction = [](const juce::String& t) { return t.getDoubleValue(); };
    tailSlider.updateText();
    dopplerLabel.setText("Doppler strength  - 1 = physical, 0 = no pitch shift", juce::dontSendNotification);
    earlySlider.setTooltip("Creative only: Physical uses 0 dB. Stored values return in Creative mode.");
    tailSlider.setTooltip("Creative only: Physical uses 0 dB. Stored values return in Creative mode.");
    dopplerSlider.setTooltip("Creative only: Physical uses 1.0. Stored values return in Creative mode.");
    diffSlider.setTooltip("Active in both modes: low diffusion can introduce comb/flanger colour in the discrete early field.");
    earlyLabel.setText("Early (dB)",juce::dontSendNotification); tailLabel.setText("Tail (dB)",juce::dontSendNotification);
    diffLabel.setText("Diffusion",juce::dontSendNotification); dopplerLabel.setText("Doppler",juce::dontSendNotification);
    dopplerAttachment = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter("doppler"), dopplerSlider);
    gainAttachment = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter("gain"), gainSlider);
    earlyAttachment = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter("early"), earlySlider);
    diffAttachment = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter("diffusion"), diffSlider);
    soloLabel.setText("Solo components (ignores Dry/Wet)", juce::dontSendNotification);
    addAndMakeVisible(soloLabel);
    juce::ToggleButton* soloButtons[] = {&soloDirect, &soloEarly, &soloTail};
    const char* soloIds[] = {"soloDirect", "soloEarly", "soloTail"};
    for (int k = 0; k < 3; ++k) {
        addAndMakeVisible(*soloButtons[k]);
        soloButtons[k]->setTooltip("Audition this component at its current level. Combine solos to hear their sum. With no solos the normal dry/wet mix returns.");
        soloAttachments[k] = std::make_unique<juce::ButtonParameterAttachment>(*proc.apvts.getParameter(soloIds[k]), *soloButtons[k]);
    }
    setupRow(radiusRow, "Mic radius", 0, 1, 0.0025, " m");
    setupRow(deccaSpacingRow, "L-R spacing", 0.5, 4.0, 0.05, " m");
    setupRow(deccaFwdRow, "C forward", 0.0, 3.0, 0.05, " m");
    setupRow(deccaTrimRow, "C trim", -18.0, 6.0, 0.5, " dB");
    setupRow(abSpacingRow, "L-R spacing", 0.2, 3.0, 0.05, " m");
    for (auto* r : {&deccaSpacingRow, &deccaFwdRow, &deccaTrimRow, &abSpacingRow}) {
        addAndMakeVisible(r->label);
        addAndMakeVisible(r->slider);
    }
    layoutLabel.setText("Output layout (virtual microphone array)", juce::dontSendNotification);
    outInfoLabel.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    outInfoLabel.setJustificationType(juce::Justification::topLeft);
    micLabel.setText("Microphone pattern (sensitivity of the listener)", juce::dontSendNotification);
    micBox.setTooltip("The shape of the virtual microphones: omni, cardioid family, figure-8, or a head model (human ears: omni at low frequencies, "
                      "a head shadow that grows with frequency; with a stereo output the capsules become ears 17.5 cm apart facing sideways)");
    micBox.onChange = [this] {
        if (updatingUI) return;
        verbp::OutputCfg o = proc.getOutputCfg();
        const int prev = o.micPattern;
        o.micPattern = micBox.getSelectedId() - 1;
        // the ears sit at the head's half-width: the radius follows the preset (and returns to the default when it is left)
        const int ears = (int)verb::MicPattern::HumanEars;
        if (o.micPattern == ears && prev != ears) o.radius = 0.0875;
        else if (prev == ears && o.micPattern != ears && std::fabs(o.radius - 0.0875) < 1e-6) o.radius = 0.1;
        proc.setOutputCfg(o);  // the engine is rebuilt in the background
    };
    layoutBox.onChange = [this] {
        if (updatingUI) return;
        const int id = layoutBox.getSelectedId();
        verbp::OutputCfg o = proc.getOutputCfg();
        o.layout = id == 1000 ? -1 : id - 1;
        proc.setOutputCfg(o);  // the engine is rebuilt in the background
    };
    ambisonicsNormLabel.setText("Ambisonics normalization", juce::dontSendNotification);
    ambisonicsLevelLabel.setText("Ambisonics level", juce::dontSendNotification);
    for (int i = 0; i < 3; ++i) {
        ambisonicsNormBox.addItem(verbp::ambisonicsNormalizationNames[(size_t)i], i + 1);
        ambisonicsLevelBox.addItem(juce::String(-3 * i) + " dB", i + 1);
    }
    ambisonicsNormBox.setTooltip("SN3D and N3D use ACN channel order. FuMa uses Furse-Malham channel order and MaxN weighting.");
    ambisonicsLevelBox.setTooltip("Attenuates all Ambisonic channels equally after normalization. AmbiX uses SN3D at 0 dB.");
    auto commitAmbisonics = [this] {
        if (updatingUI) return;
        auto output = proc.getOutputCfg();
        output.ambisonicsNormalization = ambisonicsNormBox.getSelectedId() - 1;
        output.ambisonicsLevelDb = -3 * (ambisonicsLevelBox.getSelectedId() - 1);
        proc.setOutputCfg(output);
        refreshOutputs();
    };
    ambisonicsNormBox.onChange = commitAmbisonics;
    ambisonicsLevelBox.onChange = commitAmbisonics;
    auto commitRadius = [this] {
        if (updatingUI) return;
        verbp::OutputCfg o = proc.getOutputCfg();
        o.radius = radiusRow.slider.getValue();
        proc.setOutputCfg(o);
    };
    radiusRow.slider.onDragEnd = commitRadius;
    radiusRow.slider.onValueChange = [this, commitRadius] { if (!radiusRow.slider.isMouseButtonDown()) commitRadius(); };
    auto commitArrayOpts = [this] {
        if (updatingUI) return;
        verbp::OutputCfg o = proc.getOutputCfg();
        o.deccaSpacingM = deccaSpacingRow.slider.getValue();
        o.deccaCenterForwardM = deccaFwdRow.slider.getValue();
        o.deccaCenterTrimDb = deccaTrimRow.slider.getValue();
        o.abSpacingM = abSpacingRow.slider.getValue();
        proc.setOutputCfg(o);
    };
    for (auto* r : {&deccaSpacingRow, &deccaFwdRow, &deccaTrimRow, &abSpacingRow}) {
        r->slider.onDragEnd = commitArrayOpts;
        r->slider.onValueChange = [s = &r->slider, commitArrayOpts] { if (!s->isMouseButtonDown()) commitArrayOpts(); };
    }

    tabObjects.setToggleState(true, juce::dontSendNotification);
    selectObject(0);
    showTab(0);
    refreshOutputs();
    refreshSpace();
#if VERB_WEB_UI_ENABLED
    setupNewUi();
#endif
    startTimerHz(10);
    proc.bakeDiagnosticEditorOpened(true);
}

// ---- N2: way back to the web editor. Nothing here is compiled without the web editor.
bool VerbEditor::newUiButtonShown() const {
#if VERB_WEB_UI_ENABLED
    return newUiBtn.isVisible();
#else
    return false;
#endif
}
void VerbEditor::testClickNewUi() {
#if VERB_WEB_UI_ENABLED
    if (newUiBtn.isVisible()) newUiBtn.triggerClick();
#endif
}
juce::String VerbEditor::newUiNoteText() const {
#if VERB_WEB_UI_ENABLED
    return newUiNote.isVisible() ? newUiNote.getText() : juce::String();
#else
    return {};
#endif
}
#if VERB_WEB_UI_ENABLED
void VerbEditor::setupNewUi() {
    juce::String why;
    if (!verbweb::webEditorAvailable(why)) { verbweb::recordDiagnostics("New UI button hidden: " + why); return; }
    addAndMakeVisible(newUiBtn);
    newUiBtn.getProperties().set("style", "ghost");
    newUiBtn.setTooltip("Switch to the new (web) editor. It is remembered for the next time the window is opened.");
    newUiBtn.onClick = [this] { requestNewUi(); };
    addChildComponent(newUiNote);
    newUiNote.setJustificationType(juce::Justification::centredLeft);
    newUiNote.setColour(juce::Label::textColourId, juce::Colours::khaki);
    newUiNote.setInterceptsMouseClicks(false, false);
}
void VerbEditor::requestNewUi() {
    verbweb::setPreferredUi(verbweb::UiChoice::web);  // remembered in every case
    // Inside the web shell (after "Classic UI") the swap happens in place; the classic editor must not be destroyed from
    // its own button handler, so the shell does it asynchronously.
    if (auto* shell = findParentComponentOfClass<verbweb::VerbWebEditor>()) {
        juce::Component::SafePointer<verbweb::VerbWebEditor> target(shell);
        juce::MessageManager::callAsync([target] { if (target != nullptr) target->switchToWeb("the classic UI asked for the new UI"); });
        return;
    }
    // A plain classic editor is the host's top-level editor: it cannot be replaced inside the host window, so say so.
    const auto env = juce::SystemStats::getEnvironmentVariable("VERB_UI", {}).trim().toLowerCase();
    newUiNote.setText(env.isNotEmpty() && env != "web" ? "Saved, but VERB_UI forces the classic UI - remove it, then close and reopen the plugin window."
                                                         : "New UI saved - close and reopen the plugin window.", juce::dontSendNotification);
    newUiNote.setVisible(true);
    newUiBtn.setEnabled(false);
}
#endif

VerbEditor::~VerbEditor() {
    proc.bakeDiagnosticEditorOpened(false);
    stopTimer();
    setLookAndFeel(nullptr);
}

void VerbEditor::setupRow(Row& r, const juce::String& text, double lo, double hi, double step, const juce::String& suffix) {
    addAndMakeVisible(r.label);
    addAndMakeVisible(r.slider);
    r.label.setText(text, juce::dontSendNotification);
    r.slider.setSliderStyle(juce::Slider::LinearHorizontal);
    r.slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 78, 20);
    r.slider.setRange(lo, hi, step);
    r.slider.setTextValueSuffix(suffix);
    r.slider.setNumDecimalPlacesToDisplay(step < 1 ? 2 : 0);
}

void VerbEditor::showTab(int t) {
    tab = t;
    tabObjects.setToggleState(t == 0, juce::dontSendNotification);
    tabSurfaces.setToggleState(t == 1, juce::dontSendNotification);
    tabMix.setToggleState(t == 2, juce::dontSendNotification);
    tabSpace.setToggleState(t == 3, juce::dontSendNotification);
    tabDecay.setToggleState(t == 4, juce::dontSendNotification);
    tabEnergy.setToggleState(t == 5, juce::dontSendNotification);
    energyView.setVisible(t == 5); energyView.controlsPanel().setVisible(t == 5);
    if (t == 5) energyView.update();
    decayView.setVisible(t == 4);
    if (t == 4) refreshTailSettings();
    sourceMixer.setVisible(t == 2);
    if (t == 2) sourceMixer.refresh();
    navLockBtn.setVisible(t != 2 && t != 4 && t != 5); outlinerBtn.setVisible(t != 2 && t != 4 && t != 5);
    outliner.setVisible(t != 2 && t != 4 && t != 5 && proc.outlinerVisible());
    updateLayerButtons();
    positionedDry.setVisible(t == 2);
    for (auto* c : std::initializer_list<juce::Component*>{&modeBox,&motionButton,&motionStatus,&absorptionSlider,&absorptionLabel,&targetInput,&targetApply,&targetCancel,&targetLabel,&targetResult}) c->setVisible(t == 2);
    for (int g=0;g<3;++g) { decaySliders[g].setVisible(t==2); decayLabels[g].setVisible(t==2); }
    refreshCreativeControls();
    mixLabel.setText("Dry / wet (%)",juce::dontSendNotification);
    for (auto* c : std::initializer_list<juce::Component*>{&qualityBox, &qualityLabel, &cpuModeBox, &cpuModeLabel, &qualityInfo, &rayRow.label, &rayRow.slider, &adaptiveTail}) c->setVisible(t == 4);
    for (auto* c : std::initializer_list<juce::Component*>{&toolMove, &toolBox, &toolAdd, &toolFloorZone, &toolCeilZone, &toolDelete, &toolUndo, &toolClear, &viewTop, &viewFront, &viewSide, &viewIso, &autoViewBtn}) c->setVisible(t != 4 && t != 2 && t != 5);
    for (auto* c : std::initializer_list<juce::Component*>{&soloLabel, &soloDirect, &soloEarly, &soloTail}) c->setVisible(t == 2);
    const bool s = t == 1, m = t == 2, sp = t == 3;
    updateObjectsVisibility();
    for (auto* c : std::initializer_list<juce::Component*>{&surfTitle, &selFloor, &selCeiling, &presetBox, &presetLabel, &heightRow.label, &heightRow.slider})
        c->setVisible(s);
    openSky.setVisible(s && (selKind == SelKind::Ceiling || selKind == SelKind::CeilZone));
    for (auto& r : absRows) { r.label.setVisible(s); r.slider.setVisible(s); }
    for (auto& r : scRows) { r.label.setVisible(s); r.slider.setVisible(s); }
    for (auto& r : tlRows) { r.label.setVisible(s); r.slider.setVisible(s); }
    passRow.label.setVisible(s); passRow.slider.setVisible(s);
    roughRow.label.setVisible(sp); roughRow.slider.setVisible(sp);
    diffToggle.setVisible(sp);
    for (auto* c : std::initializer_list<juce::Component*>{&gainSlider, &earlySlider, &diffSlider, &dopplerSlider, &mixSlider, &tailSlider, &gainLabel, &earlyLabel, &diffLabel,
                                                           &dopplerLabel, &mixLabel, &tailLabel})
        c->setVisible(m);
    for (auto* c : std::initializer_list<juce::Component*>{&classBox, &classLabel, &scaleRoomBtn, &scaleObjects, &scaleRow.label, &scaleRow.slider,
                                                           &wallBotRow.label, &wallBotRow.slider, &wallTopRow.label, &wallTopRow.slider, &zoneZRow.label, &zoneZRow.slider})
        c->setVisible(s);
    for (auto* c : std::initializer_list<juce::Component*>{&clutterMatBox, &clutterMatLabel, &tempRow.label, &tempRow.slider, &humRow.label, &humRow.slider, &cntRow.label, &cntRow.slider,
                                                           &minLenRow.label, &minLenRow.slider, &maxLenRow.label, &maxLenRow.slider, &tlMinRow.label, &tlMinRow.slider,
                                                           &tlMaxRow.label, &tlMaxRow.slider, &hMinRow.label, &hMinRow.slider, &hMaxRow.label, &hMaxRow.slider, &seedSlider, &seedLabel, &airInfo, &clutterInfo, &randomizeBtn, &showClutter, &showMeters, &versionLabel})
        c->setVisible(sp);
    zoneListPanel.setVisible(sp);
    if (sp) zoneListPanel.refresh();
    for (auto* c : std::initializer_list<juce::Component*>{&portalLabel, &portalTypeLabel, &portalBox, &portalEnabled, &portalLevelRow.label, &portalLevelRow.slider}) c->setVisible(sp);
    if (sp) refreshPortals();
    // The outliner reserves map space only on editing pages. Tab clicks must
    // update geometry immediately, including when returning from Mix/Decay.
    resized();
    repaint();
}

void VerbEditor::updateObjectsVisibility() {
    const bool o = tab == 0;
    keepRoutingBtn.setVisible(o);
    selLabel.setVisible(o);
    for (auto& x : sliders) x.setVisible(o);
    for (auto& x : sliderLabels) x.setVisible(o);
    for (auto* c : std::initializer_list<juce::Component*>{&pathShapeBox, &pathRadiusSlider, &pathApplyBtn, &pathEndlessBtn,
                                                           &pathWanderBtn, &pathWanderAmpSlider, &pathWanderReseedBtn}) c->setVisible(o);
    for (auto* c : std::initializer_list<juce::Component*>{&sourceBox, &addSourceBtn, &removeSourceBtn}) c->setVisible(o);
    const bool src = o && uiIsSource;
    for (auto* c : std::initializer_list<juce::Component*>{&nameEdit, &nameLabel, &formatLabel, &formatBox, &firstInLabel, &firstInBox, &srcGainLabel, &srcGainSlider, &infoLabel})
        c->setVisible(src);
    // the listener owns the output configuration: layout, microphone radius, what the track carries
    const bool lis = o && selected == verbp::kListener;
    const int effLay = proc.effectiveLayout();
    const bool ambisonic = verb::isAmbisonicLayout((verb::Layout)effLay);
    const bool decca = effLay == (int)verb::Layout::DeccaTree;
    const bool spacedAb = effLay == (int)verb::Layout::SpacedAB;
    const bool ears = proc.getOutputCfg().micPattern == (int)verb::MicPattern::HumanEars;
    const bool showRadius = lis && !ambisonic && !decca && (!spacedAb || ears);
    for (auto* c : std::initializer_list<juce::Component*>{&layoutBox, &layoutLabel, &outInfoLabel, &showMic}) c->setVisible(lis);
    for (auto* c : std::initializer_list<juce::Component*>{&micBox, &micLabel}) c->setVisible(lis && !ambisonic);
    for (auto* c : std::initializer_list<juce::Component*>{&radiusRow.label, &radiusRow.slider}) c->setVisible(showRadius);
    for (auto* c : std::initializer_list<juce::Component*>{&deccaSpacingRow.label, &deccaSpacingRow.slider,
                                                           &deccaFwdRow.label, &deccaFwdRow.slider,
                                                           &deccaTrimRow.label, &deccaTrimRow.slider}) c->setVisible(lis && decca);
    for (auto* c : std::initializer_list<juce::Component*>{&abSpacingRow.label, &abSpacingRow.slider}) c->setVisible(lis && spacedAb);
    for (auto* c : std::initializer_list<juce::Component*>{&ambisonicsNormBox, &ambisonicsNormLabel, &ambisonicsLevelBox, &ambisonicsLevelLabel}) c->setVisible(lis && ambisonic);
    chBox.setVisible(src && uiRing);
    chLabel.setVisible(src && uiRing);
    sumToggle.setVisible(src && uiMulti);
    freeToggle.setVisible(src && uiMulti && uiSpread);
    spreadRow.label.setVisible(src && uiMulti && uiSpread);
    spreadRow.slider.setVisible(src && uiMulti && uiSpread);
    patternRow.label.setVisible(src);
    patternRow.slider.setVisible(src);
}

void VerbEditor::refreshSources() {
    cfgCache = proc.getSources();
    if (selected != verbp::kListener && selected >= (int)cfgCache.size()) selected = 0;
    updatingUI = true;
    sourceBox.clear(juce::dontSendNotification);
    for (size_t i = 0; i < cfgCache.size(); ++i) sourceBox.addItem(juce::String((int)i + 1) + ": " + juce::String(cfgCache[i].name), (int)i + 1);
    sourceBox.addItem("Listener", 1000);
    sourceBox.setSelectedId(selected == verbp::kListener ? 1000 : selected + 1, juce::dontSendNotification);
    uiIsSource = selected != verbp::kListener && selected < (int)cfgCache.size();
    if (uiIsSource) {
        const verbp::SourceCfg& c = cfgCache[(size_t)selected];
        const int n = c.effectiveChannels();
        uiMulti = n > 1;
        uiRing = verbp::sourceFormats()[(size_t)c.format].channels == 0;
        uiSpread = !c.sum;
        nameEdit.setText(juce::String(c.name), false);
        selLabel.setText("Source " + juce::String(selected + 1) + ": " + juce::String(c.name), juce::dontSendNotification);
        formatBox.setSelectedId(c.format + 1, juce::dontSendNotification);
        chBox.setSelectedId(std::max(2, c.channels), juce::dontSendNotification);
        firstInBox.setSelectedId(c.firstIn + 1, juce::dontSendNotification);
        sumToggle.setToggleState(c.sum, juce::dontSendNotification);
        freeToggle.setToggleState(c.freePoints, juce::dontSendNotification);
        spreadRow.slider.setValue(c.spread, juce::dontSendNotification);
        patternRow.slider.setValue(c.pattern, juce::dontSendNotification);
        const int lfe = c.lfeChannel();
        int points = (n == 1 || c.sum) ? 1 : n - (lfe >= 0 ? 1 : 0);
        infoLabel.setText("Inputs " + juce::String(c.firstIn + 1) + "-" + juce::String(c.firstIn + n) + " -> " + juce::String(points) + " point" + (points == 1 ? "" : "s") +
                              (lfe >= 0 ? ", LFE (input " + juce::String(c.firstIn + lfe + 1) + ") goes straight to the LFE output" : ""),
                          juce::dontSendNotification);
        srcGainAttachment.reset();
        srcGainAttachment = std::make_unique<juce::SliderParameterAttachment>(*proc.apvts.getParameter(verbp::paramId(selected, 4)), srcGainSlider);
    } else {
        uiMulti = uiRing = uiSpread = false;
        srcGainAttachment.reset();
    }
    updatingUI = false;
    updateObjectsVisibility();
    resized();
}

void VerbEditor::editClutter(std::function<void(verb::ClutterCfg&)> fn) {
    proc.editScene([fn](verb::Scene& s) { fn(s.clutter); });
}

void VerbEditor::refreshSpace() {
    const verb::Scene sc = proc.getDisplayScene();
    updatingUI = true;
    const std::string curMat = (sc.clutter.material.empty() || sc.clutter.material == "Furniture_clutter")
        ? std::string{} : sc.clutter.material;
    const bool known = std::find(clutterMatNames.begin(), clutterMatNames.end(), curMat) != clutterMatNames.end();
    if (clutterMatNames.empty() || !known) {
        clutterMatBox.clear(juce::dontSendNotification);
        clutterMatNames.clear();
        auto addClutMat = [&](const std::string& raw, const juce::String& label) {
            for (const auto& existing : clutterMatNames) if (existing == raw) return;
            clutterMatNames.push_back(raw);
            clutterMatBox.addItem(label, (int)clutterMatNames.size());
        };
        addClutMat("", "Furniture clutter (default)");
        addClutMat("Tree_bark", "Tree bark");
        for (const auto& m : verb::surfacePresets()) {
            if (m.name != "Furniture_clutter")
                addClutMat(m.name, juce::String(m.name).replaceCharacter('_', ' '));
        }
        if (!curMat.empty()) addClutMat(curMat, juce::String(curMat).replaceCharacter('_', ' '));
    }
    int selId = 1;
    for (size_t i = 0; i < clutterMatNames.size(); ++i)
        if (clutterMatNames[i] == curMat) { selId = (int)i + 1; break; }
    clutterMatBox.setSelectedId(selId, juce::dontSendNotification);
    tempRow.slider.setValue(sc.tempC, juce::dontSendNotification);
    humRow.slider.setValue(sc.humidity, juce::dontSendNotification);
    cntRow.slider.setValue(sc.clutter.count, juce::dontSendNotification);
    minLenRow.slider.setValue(sc.clutter.minLen, juce::dontSendNotification);
    maxLenRow.slider.setValue(sc.clutter.maxLen, juce::dontSendNotification);
    tlMinRow.slider.setValue(sc.clutter.tlMin, juce::dontSendNotification);
    tlMaxRow.slider.setValue(sc.clutter.tlMax, juce::dontSendNotification);
    hMinRow.slider.setValue(sc.clutter.hMin, juce::dontSendNotification);
    hMaxRow.slider.setValue(sc.clutter.hMax, juce::dontSendNotification);
    seedSlider.setValue(sc.clutter.seed, juce::dontSendNotification);
    roughRow.slider.setValue(sc.roughness * 100.0, juce::dontSendNotification);
    diffToggle.setToggleState(sc.diffraction, juce::dontSendNotification);
    airInfo.setText("Speed of sound " + juce::String(verb::speedOfSound(sc.tempC), 1) + " m/s | air loss at 8 kHz " +
                        juce::String(verb::airAbsDbPerM(8000, sc.tempC, sc.humidity), 3) + " dB/m (" + juce::String(verb::airAbsDbPerM(8000, sc.tempC, sc.humidity) * 20, 1) + " dB over 20 m)",
                    juce::dontSendNotification);
    updatingUI = false;
}

// 0.6: mirrors the processor's portal list into the Space page row. Called from showTab and the timer; never notifies.
void VerbEditor::refreshPortals() {
    const auto portals = proc.getPortals();
    juce::String sig = juce::String((int)portals.size()) + "|";
    for (const auto& p : portals) sig << p.id << ':' << juce::String::fromUTF8(p.name.c_str()) << '\n';
    const bool old = updatingUI;
    updatingUI = true;
    if (sig != portalListSig) {
        portalListSig = sig;
        portalIds.clear();
        portalBox.clear(juce::dontSendNotification);
        for (const auto& p : portals) {
            portalIds.push_back(p.id);
            portalBox.addItem(juce::String(p.id) + ": " + juce::String::fromUTF8(p.name.c_str()), (int)portalIds.size());
        }
        if (portals.empty()) {
            portalBox.addItem("None", 1);
            portalBox.setItemEnabled(1, false);
        }
    }
    const verb::Portal* cur = nullptr;
    for (const auto& p : portals) if (p.id == selectedPortalId) { cur = &p; break; }
    if (!cur && !portals.empty()) cur = &portals.front();
    selectedPortalId = cur ? cur->id : -1;
    int item = 1;
    for (size_t i = 0; cur && i < portalIds.size(); ++i) if (portalIds[i] == cur->id) { item = (int)i + 1; break; }
    portalBox.setSelectedId(item, juce::dontSendNotification);
    const bool has = cur != nullptr;
    for (auto* c : std::initializer_list<juce::Component*>{&portalBox, &portalEnabled, &portalLevelRow.slider, &portalLevelRow.label, &portalTypeLabel, &portalLabel}) c->setEnabled(has);
    if (has) {
        {  // 0.6.1 FX portal: "FX" + the enabled modules in processing order (E Echo, D Dispersion; E+D = Build-up), "FX -" if none
            juce::String txt = "FX ", tip = "FX portal: ";
            int shown = 0;
            const bool build = cur->echo.enabled && cur->disp.enabled && cur->disp.buildUp;
            for (auto mod : cur->order) {
                const bool on = mod == verb::PortalModule::Echo ? cur->echo.enabled : cur->disp.enabled;
                if (!on || (build && mod == verb::PortalModule::Dispersion)) continue;
                txt << (shown ? juce::String(juce::CharPointer_UTF8("â")) : juce::String()) << (mod == verb::PortalModule::Echo ? (build ? "E+D" : "E") : "D");
                tip << (shown ? ", then " : "") << (mod == verb::PortalModule::Echo ? (build ? "Echo with Dispersion build-up" : "Echo") : "Dispersion");
                ++shown;
            }
            if (!shown) { txt << "-"; tip << "no module (one clean arrival)"; }
            portalTypeLabel.setText(txt, juce::dontSendNotification);
            portalTypeLabel.setTooltip(tip);
        }
        portalEnabled.setToggleState(cur->enabled, juce::dontSendNotification);
        if (!portalLevelRow.slider.isMouseButtonDown()) portalLevelRow.slider.setValue(cur->levelDb, juce::dontSendNotification);
    } else {
        portalEnabled.setToggleState(false, juce::dontSendNotification);
    }
    updatingUI = old;
}

// Re-reads the processor's LATEST list, changes only the field the control owns and writes the list back, so this row never
// overwrites a position / width / echo setting the WebView changed after the row was last refreshed.
void VerbEditor::editSelectedPortal(const std::function<void(verb::Portal&)>& fn) {
    if (selectedPortalId < 0) return;
    auto list = proc.getPortals();
    bool found = false;
    for (auto& p : list)
        if (p.id == selectedPortalId) { fn(p); found = true; break; }
    if (found) proc.editScenePortals(std::move(list));
}

void VerbEditor::editSource(std::function<void(verbp::SourceCfg&)> fn) {
    if (!uiIsSource || selected >= (int)cfgCache.size()) return;
    auto v = proc.getSources();
    if (selected >= (int)v.size()) return;
    fn(v[(size_t)selected]);
    proc.setSources(v);  // structural: the engine is rebuilt in the background
    cfgCache = v;
    refreshSources();
}

void VerbEditor::refreshOutputs() {
    const verbp::OutputCfg o = proc.getOutputCfg();
    updatingUI = true;
    layoutBox.clear(juce::dontSendNotification);
    layoutBox.addItem("Match the track's channel count (auto)", 1000);
    const auto& defs = verb::layoutDefs();
    for (size_t i = 0; i < defs.size(); ++i)
        layoutBox.addItem(juce::String(defs[i].name) + (defs[i].channels > 0 ? "  (" + juce::String(defs[i].channels) + " ch)" : ""), (int)defs[i].id + 1);
    layoutBox.setSelectedId(o.layout < 0 ? 1000 : o.layout + 1, juce::dontSendNotification);
    radiusRow.slider.setValue(o.radius, juce::dontSendNotification);
    deccaSpacingRow.slider.setValue(o.deccaSpacingM, juce::dontSendNotification);
    deccaFwdRow.slider.setValue(o.deccaCenterForwardM, juce::dontSendNotification);
    deccaTrimRow.slider.setValue(o.deccaCenterTrimDb, juce::dontSendNotification);
    abSpacingRow.slider.setValue(o.abSpacingM, juce::dontSendNotification);
    micBox.clear(juce::dontSendNotification);
    for (const auto& d : verb::micPatternDefs()) micBox.addItem(d.name, (int)d.id + 1);
    micBox.setSelectedId(std::min(std::max(o.micPattern, 0), (int)verb::MicPattern::HumanEars) + 1, juce::dontSendNotification);
    juce::String lname = "?";
    for (auto& d : defs) if ((int)d.id == proc.effectiveLayout()) lname = d.name;
    const int rendered = proc.numOutputChannels(), trackOut = proc.hostOutputChannels();
    juce::String info = "Output: " + lname + ", " + juce::String(rendered) + " channel(s) -> track channels 1-" + juce::String(rendered) + ".\n" +
                        "The track has " + juce::String(proc.hostInputChannels()) + " in / " + juce::String(trackOut) +
                        " out: the inputs only carry the sources and do not decide the output. " + juce::String(proc.numPoints()) + " source point(s).";
    if (o.layout >= 0 && verb::layoutDefs()[(size_t)std::min((size_t)o.layout, verb::layoutDefs().size() - 1)].channels > trackOut)
        info += "\nThe layout has more channels than the track can carry: only the first " + juce::String(trackOut) + " are rendered.";
    if (verb::isAmbisonicLayout((verb::Layout)proc.effectiveLayout()) && o.ambisonicsNormalization == 2
        && defs[(size_t)proc.effectiveLayout()].channels > trackOut)
        info += "\nFuMa requires a bus wide enough for all components. Missing components are silent.";
    outInfoLabel.setText(info, juce::dontSendNotification);
    ambisonicsNormBox.setSelectedId(o.ambisonicsNormalization + 1, juce::dontSendNotification);
    ambisonicsLevelBox.setSelectedId(1 - o.ambisonicsLevelDb / 3, juce::dontSendNotification);
    updatingUI = false;
    updateObjectsVisibility();
    resized();
}

void VerbEditor::selectObject(int obj) {
    selKind = SelKind::Object;
    surfaceSelection.clear(); selWalls.clear(); refreshOutliner();
    selected = obj;
    const bool lis = obj == verbp::kListener;
    sliderLabels[3].setText(lis ? "Yaw" : "Azimuth", juce::dontSendNotification);
    selLabel.setText(lis ? "Listener" : "Source " + juce::String(obj + 1), juce::dontSendNotification);
    updateSliderRanges();
    syncSliders();
    syncClassicPathControls();
    refreshSurface();
    refreshSources();
    repaint();
}

void VerbEditor::selectSurface(SelKind kind, int wall, bool expandGroups) {
    const int k = kind == SelKind::Wall ? 1 : kind == SelKind::Floor ? 2 : kind == SelKind::Ceiling ? 3 : kind == SelKind::FloorZone ? 4 : kind == SelKind::CeilZone ? 5 : 0;
    setSurfaceSelection(k ? std::vector<verbp::SurfaceRef>{{k, wall}} : std::vector<verbp::SurfaceRef>(), expandGroups);
}

std::vector<verbp::SurfaceRef> VerbEditor::currentSurfaceSelection() const {
    if (selKind == SelKind::Object) return {};
    if (selKind == SelKind::Wall && !selWalls.empty()) {
        // Older wall-selection tools still fill selWalls directly.
        auto result = surfaceSelection;
        result.erase(std::remove_if(result.begin(), result.end(), [](auto ref) { return ref.kind == 1; }), result.end());
        for (int index : selWalls) result.push_back({1, index});
        return result;
    }
    return surfaceSelection;
}

bool VerbEditor::isSurfaceSelected(verbp::SurfaceRef ref) const {
    const auto refs = currentSurfaceSelection(); return std::find(refs.begin(), refs.end(), ref) != refs.end();
}

void VerbEditor::setSurfaceSelection(std::vector<verbp::SurfaceRef> refs, bool groups) {
    const auto scene = proc.getDisplayScene();
    refs.erase(std::remove_if(refs.begin(), refs.end(), [&](auto ref) { return verbp::surfaceTag(scene, ref) == nullptr; }), refs.end());
    surfaceSelection = groups ? verbp::expandSurfaceGroups(scene, refs) : refs;
    selWalls.clear(); for (auto ref : surfaceSelection) if (ref.kind == 1) selWalls.push_back(ref.index);
    if (surfaceSelection.empty()) { selKind = SelKind::Object; selWall = -1; }
    else {
        const auto ref = surfaceSelection.front(); selWall = ref.index;
        selKind = ref.kind == 1 ? SelKind::Wall : ref.kind == 2 ? SelKind::Floor : ref.kind == 3 ? SelKind::Ceiling : ref.kind == 4 ? SelKind::FloorZone : SelKind::CeilZone;
    }
    showTab(1);
    refreshSurface();
    refreshOutliner();
    resized();
    repaint();
}

void VerbEditor::refreshOutliner() { outliner.refresh(proc.getDisplayScene(), currentSurfaceSelection()); }

void VerbEditor::linkSurfaces(const juce::String& requestedName) {
    auto refs = currentSurfaceSelection();
    refs.erase(std::remove_if(refs.begin(), refs.end(), [](auto ref) { return ref.kind == 2 || ref.kind == 3; }), refs.end());
    if (refs.size() < 2) return;
    const auto scene = proc.getDisplayScene();
    const auto base = requestedName.trim().isEmpty() ? juce::String("Construction") : requestedName.trim();
    juce::String name = base;
    auto conflicts = [&](const juce::String& n) {
        for (auto ref : verbp::surfaceRefs(scene)) if (verbp::surfaceTag(scene, ref)->group == n.toStdString()
            && std::find(refs.begin(), refs.end(), ref) == refs.end()) return true;
        return false;
    };
    for (int suffix = 2; conflicts(name); ++suffix) name = base + " " + juce::String(suffix);
    pushUndo(); proc.editSceneMetadata([refs, name](verb::Scene& s) {
        for (auto ref : refs) if (auto* tag = verbp::surfaceTag(s, ref)) tag->group = name.toStdString();
    }); setSurfaceSelection(refs);
}

void VerbEditor::unlinkSurfaces() {
    const auto refs = currentSurfaceSelection(); if (refs.empty()) return;
    pushUndo(); proc.editSceneMetadata([refs](verb::Scene& s) {
        for (auto ref : refs) if (auto* tag = verbp::surfaceTag(s, ref)) tag->group.clear();
    }); setSurfaceSelection(refs, false);
}

bool VerbEditor::canPickSurface(const verb::Scene& scene, verbp::SurfaceRef ref) const {
    const auto* tag = verbp::surfaceTag(scene, ref); if (!tag || tag->hidden || tag->locked) return false;
    int layer = ref.kind == 1 ? (int)LayerWalls : ref.kind == 2 ? (int)LayerFloors : (int)LayerCeilings;
    if (ref.kind == 4 || ref.kind == 5) layer = zoneLayer((ref.kind == 4 ? scene.floorZones : scene.ceilZones)[(size_t)ref.index], ref.kind == 5);
    return layerMode[layer] == 0;
}

bool VerbEditor::beginConstructionDrag(verbp::SurfaceRef ref, const juce::MouseEvent& event) {
    const auto scene = proc.getDisplayScene(); const auto* tag = verbp::surfaceTag(scene, ref);
    auto refs = currentSurfaceSelection();
    const bool selected = std::find(refs.begin(), refs.end(), ref) != refs.end();
    if (event.mods.isAltDown() || (!selected && (!tag || tag->group.empty())) || (selected && refs.size() < 2 && (!tag || tag->group.empty()))) return false;
    if (!selected) setSurfaceSelection({ref});
    refs = currentSurfaceSelection();
    if (verbp::surfacesLocked(scene, refs)) return true;
    pushUndo(); constructionOriginal = scene; constructionSelection = refs;
    view.toWorld(event.position, dragStartX, dragStartY);
    dragMode = DragMode::Construction; lockView = true; pickPending = false;
    return true;
}

double VerbEditor::paramValue(int obj, int k) const { return proc.apvts.getRawParameterValue(verbp::paramId(obj, k))->load(); }

void VerbEditor::setParam(const juce::String& id, double v) {
    if (auto* p = proc.apvts.getParameter(id)) p->setValueNotifyingHost(p->convertTo0to1((float)v));
}

// ---------- room library / IR export ----------
juce::File VerbEditor::libraryDir() {
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("SBP").getChildFile("Verb Room").getChildFile("Rooms");
}

void VerbEditor::refreshRoomBox() {
    roomBox.clear(juce::dontSendNotification);
    roomBox.addSectionHeading("Built-in rooms");
    for (size_t i = 0; i < builtins.size(); ++i) roomBox.addItem(juce::String(builtins[i].name), (int)i + 1);
    userRooms.clear();
    const auto dir = libraryDir();
    if (dir.isDirectory()) {
        for (auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.txt;*.verbroom")) userRooms.push_back(f);
        std::sort(userRooms.begin(), userRooms.end(), [](const juce::File& a, const juce::File& b) { return a.getFileName().compareIgnoreCase(b.getFileName()) < 0; });
    }
    if (!userRooms.empty()) {
        roomBox.addSectionHeading("My rooms");
        for (size_t i = 0; i < userRooms.size(); ++i) roomBox.addItem(userRooms[i].getFileNameWithoutExtension(), 100 + (int)i);
    }
    roomBox.addSeparator();
    roomBox.addItem("Load from file ...", 1000);
    roomBox.addItem("Open my library folder", 1001);
    roomBox.setSelectedId(0, juce::dontSendNotification);
}

void VerbEditor::loadRoomText(const juce::String& text, const juce::String& name) {
    if (name.endsWithIgnoreCase(".verbroom")) {
        juce::String error;
        if (!proc.loadRoomPresetText(text, error)) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Cannot load preset", error);
            return;
        }
    } else {
        proc.loadSceneText(text, name, true);
    }
    undoStack.clear();
    selKind = SelKind::Object;
    selWall = -1;
    zonePts.clear();
}

void VerbEditor::onRoomChosen() {
    const int id = roomBox.getSelectedId();
    roomBox.setSelectedId(0, juce::dontSendNotification);  // it is a menu, not a state: the same room can be chosen again
    if (id >= 1 && id <= (int)builtins.size()) {
        chooseBuiltinRoom(id - 1);
    } else if (id >= 100 && id < 100 + (int)userRooms.size()) {
        const auto f = userRooms[(size_t)id - 100];
        if (f.existsAsFile()) loadRoomText(f.loadFileAsString(), f.getFileName());
    } else if (id == 1000) {
        chooseScene();
    } else if (id == 1001) {
        auto dir = libraryDir();
        dir.createDirectory();
        dir.revealToUser();
    }
}

void VerbEditor::saveRoomDialog() {
    auto* w = new juce::AlertWindow("Save room", "Name of the room in your library (" + libraryDir().getFullPathName() + "):", juce::MessageBoxIconType::NoIcon);
    w->addTextEditor("name", juce::File(proc.getSceneName()).getFileNameWithoutExtension());
    w->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<VerbEditor> self(this);
    w->enterModalState(true, juce::ModalCallbackFunction::create([self, w](int result) {
                           if (result != 1 || self == nullptr) return;
                           const auto name = juce::File::createLegalFileName(w->getTextEditorContents("name").trim());
                           if (name.isEmpty()) return;
                           auto dir = libraryDir();
                           const auto preset = self->proc.getRoomPresetText();
                           if (preset.isEmpty()) {
                               juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Cannot save preset", "Wait for the room to finish loading, then save again.");
                               return;
                           }
                           auto f = dir.getChildFile(name + ".verbroom");
                           auto save = [self, f, preset](int result) {
                               if (result != 1 || self == nullptr) return;
                               if (!f.getParentDirectory().createDirectory() || !f.replaceWithText(preset)) {
                                   juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Cannot save preset", "Could not write " + f.getFullPathName());
                                   return;
                               }
                               self->refreshRoomBox();
                           };
                           if (f.existsAsFile())
                               juce::AlertWindow::showAsync(juce::MessageBoxOptions().withIconType(juce::MessageBoxIconType::QuestionIcon)
                                   .withTitle("Replace preset?").withMessage(f.getFileName() + " already exists.")
                                   .withButton("Replace").withButton("Cancel"), save);
                           else save(1);
                       }),
                       true);
}

void VerbEditor::exportDialog() {
    if (proc.getExportState() == 1) return;
    chooser = std::make_unique<juce::FileChooser>("Folder for the impulse responses", libraryDir().getParentDirectory().getChildFile("IR"));
    juce::Component::SafePointer<VerbEditor> self(this);
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectDirectories, [self](const juce::FileChooser& fc) {
        if (self == nullptr) return;
        const auto dir = fc.getResult();
        if (dir == juce::File()) return;
        self->exportShown = true;
        self->proc.startExportIR(dir, self->exportOpts);
    });
}

void VerbEditor::chooseScene() {
    chooser = std::make_unique<juce::FileChooser>("Choose a room preset or scene", juce::File(), "*.verbroom;*.txt");
    juce::Component::SafePointer<VerbEditor> self(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [self](const juce::FileChooser& fc) {
        if (self == nullptr) return;
        auto f = fc.getResult();
        if (f.existsAsFile()) self->loadRoomText(f.loadFileAsString(), f.getFileName());
    });
}

// ---------- objects tab ----------
void VerbEditor::updateSliderRanges() {
    double b[4];
    const verb::Scene dsc = proc.getDisplayScene();
    const double height = dsc.ceilMat < 0 ? 30.0 : dsc.height;  // an open sky has no ceiling to stay under
    const bool bounded = proc.getBounds(b);
    const auto ar = proc.getAutomationRange();
    updatingUI = true;
    // the range always contains the object's current value, so a position dragged far away still shows correctly
    const double vx = paramValue(selected, 0), vy = paramValue(selected, 1), vz = paramValue(selected, 2);
    if (!ar.isDefault()) {
        sliders[0].setRange(std::min(ar.xMin, vx), std::max(ar.xMax, vx), 0.001);
        sliders[1].setRange(std::min(ar.yMin, vy), std::max(ar.yMax, vy), 0.001);
        sliders[2].setRange(std::min(ar.zMin, vz), std::max(ar.zMax, vz), 0.001);
    } else {
        sliders[0].setRange(std::min(bounded ? b[0] : -50.0, vx - 1.0), std::max(bounded ? b[1] : 50.0, vx + 1.0), 0.001);
        sliders[1].setRange(std::min(bounded ? b[2] : -50.0, vy - 1.0), std::max(bounded ? b[3] : 50.0, vy + 1.0), 0.001);
        sliders[2].setRange(0.0, std::max(0.1, height), 0.001);
    }
    sliders[3].setRange(-180.0, 180.0, 0.1);
    updatingUI = false;
}

void VerbEditor::syncSliders() {
    const double vx = paramValue(selected, 0), vy = paramValue(selected, 1), vz = paramValue(selected, 2);  // dragged/automated beyond the range?
    if (vx < sliders[0].getMinimum() || vx > sliders[0].getMaximum()
        || vy < sliders[1].getMinimum() || vy > sliders[1].getMaximum()
        || vz < sliders[2].getMinimum() || vz > sliders[2].getMaximum()) updateSliderRanges();
    updatingUI = true;
    for (int k = 0; k < 4; ++k)
        if (!sliders[(size_t)k].isMouseButtonDown()) sliders[(size_t)k].setValue(paramValue(selected, k), juce::dontSendNotification);
    updatingUI = false;
    syncClassicPathControls();
}

void VerbEditor::syncClassicPathControls() {
    const auto p = proc.getMovementPath(selected);
    const bool hasPath = p.points.size() >= 2;
    const bool old = updatingUI;
    updatingUI = true;
    pathEndlessBtn.setToggleState(hasPath && p.closed && p.endless, juce::dontSendNotification);
    pathWanderBtn.setToggleState(hasPath && p.wander.enabled, juce::dontSendNotification);
    pathWanderAmpSlider.setValue(std::clamp(p.wander.ampHorizM, 0.0, 5.0), juce::dontSendNotification);
    pathWanderBtn.setEnabled(hasPath);
    pathWanderAmpSlider.setEnabled(hasPath);
    pathWanderReseedBtn.setEnabled(hasPath);
    updatingUI = old;
}

void VerbEditor::applyClassicPathShape() {
    verbp::PathShapeParams sp;
    sp.kind = (verbp::PathShapeKind)std::clamp(pathShapeBox.getSelectedId() - 1, 0, 7);
    const auto existing = proc.getMovementPath(selected);
    if (existing.points.size() >= 2) {
        double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
        for (const auto& pt : existing.points) {
            x0 = std::min(x0, pt[0]); x1 = std::max(x1, pt[0]);
            y0 = std::min(y0, pt[1]); y1 = std::max(y1, pt[1]);
        }
        sp.cx = 0.5 * (x0 + x1);
        sp.cy = 0.5 * (y0 + y1);
        sp.z = existing.points.front()[2];
    } else {
        sp.cx = paramValue(selected, 0);
        sp.cy = paramValue(selected, 1);
        sp.z = paramValue(selected, 2);
    }
    sp.radiusX = std::clamp(pathRadiusSlider.getValue(), 0.2, 50.0);
    sp.radiusY = (sp.kind == verbp::PathShapeKind::Square) ? sp.radiusX
               : (sp.kind == verbp::PathShapeKind::Figure8) ? 0.5 * sp.radiusX
               : (sp.kind == verbp::PathShapeKind::Star) ? 0.3819660112501051 * sp.radiusX
               : (sp.kind == verbp::PathShapeKind::Spiral) ? 0.25 * sp.radiusX
               : 0.6 * sp.radiusX;
    sp.nodes = (sp.kind == verbp::PathShapeKind::Spiral) ? 24 : 16;
    const auto sc = proc.getDisplayScene();
    const auto fit = verbp::generatePathShapeForRoom(sp, &sc, true);
    juce::Array<juce::var> pts;
    for (const auto& q : fit.path.points) {
        juce::Array<juce::var> xyz;
        xyz.add(q[0]); xyz.add(q[1]); xyz.add(q[2]);
        pts.add(juce::var(xyz));
    }
    auto* cmdObj = new juce::DynamicObject();
    cmdObj->setProperty("op", "path.set");
    cmdObj->setProperty("object", selected);
    cmdObj->setProperty("points", pts);
    cmdObj->setProperty("enabled", true);
    cmdObj->setProperty("closed", true);
    cmdObj->setProperty("smooth", fit.path.smooth);
    cmdObj->setProperty("endless", pathEndlessBtn.getToggleState());
    if (!existing.wander.isDefault()) {
        auto* wObj = new juce::DynamicObject();
        wObj->setProperty("enabled", existing.wander.enabled);
        wObj->setProperty("ampHorizM", existing.wander.ampHorizM);
        wObj->setProperty("ampVertM", existing.wander.ampVertM);
        wObj->setProperty("rateHz", existing.wander.rateHz);
        wObj->setProperty("smoothness", existing.wander.smoothness);
        wObj->setProperty("pinEnds", existing.wander.pinEnds);
        wObj->setProperty("horizOnly", existing.wander.horizOnly);
        wObj->setProperty("seed", (int)existing.wander.seed);
        cmdObj->setProperty("wander", juce::var(wObj));
    }
    proc.getEditorSession().run(juce::var(cmdObj));
    syncClassicPathControls();
    repaint();
}

// ---------- surfaces tab ----------
void VerbEditor::refreshSurface() {
    verb::Scene sc = proc.getDisplayScene();
    int mi = -1;
    juce::String title = "Select a wall on the map, or:";
    if (selKind == SelKind::Wall && selWall >= 0 && selWall < (int)sc.walls.size()) {
        const auto& w = sc.walls[(size_t)selWall];
        mi = w.mat;
        title = "Wall " + juce::String(selWall + 1) + "  (" + juce::String(std::hypot(w.bx - w.ax, w.by - w.ay), 2) + " m)";
        if (selWalls.size() > 1) title = juce::String((int)selWalls.size()) + " walls selected  (edits apply to all)";
    } else if (selKind == SelKind::Floor) {
        mi = sc.floorMat;
        title = "Floor";
    } else if (selKind == SelKind::Ceiling) {
        mi = sc.ceilMat;
        title = sc.ceilMat < 0 ? "Ceiling (open sky)" : "Ceiling";
    } else if (selKind == SelKind::FloorZone && selWall >= 0 && selWall < (int)sc.floorZones.size()) {
        mi = sc.floorZones[(size_t)selWall].mat;
        title = "Floor zone " + juce::String(selWall + 1);
    } else if (selKind == SelKind::CeilZone && selWall >= 0 && selWall < (int)sc.ceilZones.size()) {
        mi = sc.ceilZones[(size_t)selWall].mat;
        title = "Ceiling zone " + juce::String(selWall + 1) + (mi < 0 ? " (opening)" : "");
    } else if (selKind == SelKind::Wall || selKind == SelKind::FloorZone || selKind == SelKind::CeilZone) {
        selKind = SelKind::Object;
    }
    surfTitle.setText(title, juce::dontSendNotification);
    const bool zoneCeil = selKind == SelKind::CeilZone;
    openSky.setButtonText(zoneCeil ? "Opening (no ceiling here)" : "Open sky (no ceiling)");
    openSky.setVisible(tab == 1 && (selKind == SelKind::Ceiling || zoneCeil));
    updatingUI = true;
    openSky.setToggleState(zoneCeil ? mi < 0 : sc.ceilMat < 0, juce::dontSendNotification);
    heightRow.slider.setValue(sc.height, juce::dontSendNotification);
    const bool isWall = selKind == SelKind::Wall && selWall >= 0 && selWall < (int)sc.walls.size();
    wallBotRow.slider.setEnabled(isWall);
    wallTopRow.slider.setEnabled(isWall);
    {
        const bool isZone = (selKind == SelKind::FloorZone && selWall >= 0 && selWall < (int)sc.floorZones.size()) ||
                            (selKind == SelKind::CeilZone && selWall >= 0 && selWall < (int)sc.ceilZones.size());
        zoneZRow.slider.setEnabled(isZone && !(selKind == SelKind::CeilZone && sc.ceilZones[(size_t)selWall].mat < 0));
        const double z = !isZone ? -1.0 : (selKind == SelKind::FloorZone ? sc.floorZones[(size_t)selWall].z : sc.ceilZones[(size_t)selWall].z);
        zoneZRow.slider.setValue(z < 0 ? 0.0 : z, juce::dontSendNotification);
    }
    wallBotRow.slider.setRange(0.0, std::max(0.1, sc.height), 0.05);
    wallTopRow.slider.setRange(0.1, std::max(0.2, sc.height), 0.05);
    if (isWall) {
        const auto& w = sc.walls[(size_t)selWall];
        wallBotRow.slider.setValue(std::min(w.z0, sc.height), juce::dontSendNotification);
        wallTopRow.slider.setValue(w.z1 >= sc.height ? sc.height : w.z1, juce::dontSendNotification);  // the maximum = full height
    }
    const auto selectedRefs = currentSurfaceSelection();
    const bool locked = verbp::surfacesLocked(sc, selectedRefs);
    if (!selectedRefs.empty()) if (auto* tag = verbp::surfaceTag(sc, selectedRefs.front())) {
        if (selectedRefs.size() > 1) surfTitle.setText((tag->group.empty() ? "Selection" : juce::String(tag->group))
            + " (" + juce::String((int)selectedRefs.size()) + " surfaces)", juce::dontSendNotification);
        else if (!tag->name.empty()) surfTitle.setText(tag->name, juce::dontSendNotification);
    }
    const bool on = mi >= 0 && mi < (int)sc.mats.size() && !locked;
    if (locked) surfTitle.setText("Locked selection - unlock in Outliner", juce::dontSendNotification);
    const bool single = selectedRefs.size() <= 1;
    wallBotRow.slider.setEnabled(isWall && !locked && single); wallTopRow.slider.setEnabled(isWall && !locked && single);
    zoneZRow.slider.setEnabled(zoneZRow.slider.isEnabled() && !locked && single);
    const bool roomLocked = verbp::surfacesLocked(sc, verbp::surfaceRefs(sc));
    heightRow.slider.setEnabled(!roomLocked); scaleRow.slider.setEnabled(!roomLocked);
    scaleRoomBtn.setEnabled(!roomLocked);
    openSky.setEnabled(!locked);
    for (auto& r : absRows) r.slider.setEnabled(on);
    for (auto& r : scRows) r.slider.setEnabled(on);
    for (auto& r : tlRows) r.slider.setEnabled(on);
    passRow.slider.setEnabled(on);
    presetBox.setEnabled(on);
    classBox.setEnabled(on);
    if (mi >= 0 && mi < (int)sc.mats.size()) {
        const verb::Material& m = sc.mats[(size_t)mi];
        for (int b = 0; b < 7; ++b) absRows[(size_t)b].slider.setValue(m.alpha[(size_t)b] * 100.0, juce::dontSendNotification);
        scRows[0].slider.setValue(m.scatter * 100.0, juce::dontSendNotification);
        scRows[1].slider.setValue((m.scatterHf < 0 ? m.scatter : m.scatterHf) * 100.0, juce::dontSendNotification);
        {
            double mt = 0;
            for (int b = 0; b < 7; ++b) mt += m.tau[(size_t)b] / 7.0;
            passRow.slider.setValue(std::max(0.0, 100.0 * (1.0 - tlFromTau(mt) / 60.0)), juce::dontSendNotification);
        }
        tlRows[0].slider.setValue(tlFromTau((m.tau[0] + m.tau[1]) / 2), juce::dontSendNotification);
        tlRows[1].slider.setValue(tlFromTau((m.tau[2] + m.tau[3]) / 2), juce::dontSendNotification);
        tlRows[2].slider.setValue(tlFromTau((m.tau[4] + m.tau[5] + m.tau[6]) / 3), juce::dontSendNotification);
        int id = 1000;
        const auto& pr = verb::surfacePresets();
        for (size_t i = 0; i < pr.size(); ++i)
            if (pr[i].name == m.name) id = (int)i + 1;
        presetBox.setSelectedId(id, juce::dontSendNotification);
        classBox.setSelectedId(std::min(std::max(m.cls, 0), (int)verb::SC_Custom) + 1, juce::dontSendNotification);
    } else {
        presetBox.setSelectedId(0, juce::dontSendNotification);
    }
    updatingUI = false;
}

void VerbEditor::editSurface(std::function<void(verb::Material&)> fn) {
    const int kind = selKind == SelKind::Wall ? 1 : selKind == SelKind::Floor ? 2 : selKind == SelKind::Ceiling ? 3
                     : selKind == SelKind::FloorZone ? 4 : selKind == SelKind::CeilZone ? 5 : 0;
    const int wall = selWall;
    if (kind == 0) return;
    const auto refs = currentSurfaceSelection();
    if (verbp::surfacesLocked(proc.getDisplayScene(), refs)) return;
    // every selected wall takes the change (each keeps its own material, only the edited property is set)
    std::vector<int> targets{wall};
    if (kind == 1 && !selWalls.empty()) targets = selWalls;
    proc.editScene([kind, targets, fn, refs](verb::Scene& s) {
        auto surfaces = refs;
        if (surfaces.empty()) for (int index : targets) surfaces.push_back({kind, index});
        for (auto ref : surfaces) {
            const int idx = ownMaterialFor(s, ref.kind, ref.index);
            if (idx < 0) continue;
            verb::Material& m = s.mats[(size_t)idx];
            fn(m);
            for (int b = 0; b < verb::NB; ++b) {  // energy bookkeeping: absorbed + transmitted <= 1
                m.alpha[(size_t)b] = std::min(1.0, std::max(0.0, m.alpha[(size_t)b]));
                m.tau[(size_t)b] = std::min(1.0, std::max(0.0, m.tau[(size_t)b]));
                if (m.alpha[(size_t)b] + m.tau[(size_t)b] > 1.0) m.alpha[(size_t)b] = 1.0 - m.tau[(size_t)b];
            }
        }
    });
}

void VerbEditor::pushUndo() {
    undoStack.push_back({proc.getDisplayScene(), proc.getRevision()});
    if (undoStack.size() > 60) undoStack.erase(undoStack.begin());
}

void VerbEditor::undo() {
    auto& session = proc.getEditorSession();
    if (session.canUndo() && (undoStack.empty() || session.lastUndoRevision() > undoStack.back().revision)) {
        if (session.undo().ok) {
            const auto sc = proc.getDisplayScene();
            selWalls.erase(std::remove_if(selWalls.begin(), selWalls.end(), [&](int i) { return i >= (int)sc.walls.size(); }), selWalls.end());
            if ((selKind == SelKind::Wall && selWall >= (int)sc.walls.size()) || (selKind == SelKind::FloorZone && selWall >= (int)sc.floorZones.size()) ||
                (selKind == SelKind::CeilZone && selWall >= (int)sc.ceilZones.size())) { selKind = SelKind::Object; selWall = -1; }
            refreshSurface();
            syncClassicPathControls();
            repaint();
        }
        return;
    }
    if (undoStack.empty()) return;
    verb::Scene snap = std::move(undoStack.back().scene);
    undoStack.pop_back();
    proc.editScene([snap](verb::Scene& s) { const auto layers = s.layerModes; s = snap; s.layerModes = layers; });  // view masks are not part of undo
    selWalls.erase(std::remove_if(selWalls.begin(), selWalls.end(), [&](int i) { return i >= (int)snap.walls.size(); }), selWalls.end());
    if ((selKind == SelKind::Wall && selWall >= (int)snap.walls.size()) || (selKind == SelKind::FloorZone && selWall >= (int)snap.floorZones.size()) ||
        (selKind == SelKind::CeilZone && selWall >= (int)snap.ceilZones.size())) { selKind = SelKind::Object; selWall = -1; }
    refreshSurface();
    repaint();
}

void VerbEditor::deleteSelectedWall() {
    if (selWall < 0 || (selKind != SelKind::Wall && selKind != SelKind::FloorZone && selKind != SelKind::CeilZone)) return;
    const auto refs = currentSurfaceSelection();
    if (verbp::surfacesLocked(proc.getDisplayScene(), refs)) return;
    pushUndo();
    proc.editScene([refs](verb::Scene& s) {
        for (int kind : {1, 4, 5}) {
            std::vector<int> indices;
            for (auto ref : refs) if (ref.kind == kind) indices.push_back(ref.index);
            std::sort(indices.begin(), indices.end(), std::greater<int>());
            indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
            for (int index : indices) {
                if (kind == 1 && index >= 0 && index < (int)s.walls.size()) s.walls.erase(s.walls.begin() + index);
                if (kind == 4 && index >= 0 && index < (int)s.floorZones.size()) s.floorZones.erase(s.floorZones.begin() + index);
                if (kind == 5 && index >= 0 && index < (int)s.ceilZones.size()) s.ceilZones.erase(s.ceilZones.begin() + index);
            }
        }
    });
    surfaceSelection.clear();
    selKind = SelKind::Object;
    selWall = -1;
    selWalls.clear();
    refreshSurface();
    repaint();
}

void VerbEditor::clearRoom() {
    pushUndo();
    proc.editScene([](verb::Scene& s) {
        s.walls.clear();
        s.floorZones.clear();
        s.ceilZones.clear();
        s.clutter.count = 0;
        s.roughness = 0;
    });
    selKind = SelKind::Object;
    selWall = -1;
    selWalls.clear();
    zonePts.clear();
    refreshSurface();
    refreshSpace();
    repaint();
}

bool VerbEditor::keyPressed(const juce::KeyPress& key) {
    if (tab == 5) return false;
    if (!zonePts.empty()) {  // drawing a zone: Enter closes it, Escape drops it
        if (key == juce::KeyPress::returnKey) { finishZone(); return true; }
        if (key == juce::KeyPress::escapeKey) { zonePts.clear(); repaint(); return true; }
    }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) { deleteSelectedWall(); return true; }
    if (key.getModifiers().isCommandDown() && (key.getTextCharacter() == 'z' || key.getTextCharacter() == 'Z')) { undo(); return true; }
    if (plane == Plane::Iso && !key.getModifiers().isCommandDown() && !key.getModifiers().isAltDown()) {  // 3D camera shortcuts
        const auto ch = key.getTextCharacter();
        if (ch == 'f' || ch == 'F') {
            setup3D(proc.getDisplayScene());
            if (key.getModifiers().isShiftDown()) frameSelection3D(); else frameAll3D();
            repaint();
            return true;
        }
        if (key == juce::KeyPress::homeKey) { cam = verbp::Cam3D(); camSceneName = {}; repaint(); return true; }
    }
    return false;
}

// ---------- timer / view ----------
void VerbEditor::timerCallback() {
    auto s = proc.getStatus();
    const int st = proc.getLoadState();
    const uint64_t ser = proc.getSceneSerial();
    if (tab == 3) zoneListPanel.refresh();  // V04e: zones edited elsewhere (state load, automation of the WebView) show up here
    if (tab == 3) refreshPortals();         // 0.6: portals edited by the WebView / a preset or project load show up here
    if (tab == 2) {
        using State = verb::Engine::MotionTailState;
        const auto motion = proc.webMotionTailState();
        motionButton.setToggleState(motion != State::Off, juce::dontSendNotification);
        motionStatus.setText(motion == State::Ready ? "Motion: ready"
            : motion == State::Preparing ? "Motion: preparing tail..." : "", juce::dontSendNotification);
    }
    syncLayers();  // a project, preset or room load may have changed the masks
    bool exporting = false;
    if (exportShown) {  // the export's progress / result replaces the scene status until the scene status changes again
        const int es = proc.getExportState();
        statusLabel.setText(proc.getExportMessage(), juce::dontSendNotification);
        statusLabel.setColour(juce::Label::textColourId, es == 3 ? juce::Colours::salmon : es == 2 ? juce::Colours::lightgreen : juce::Colours::khaki);
        if (es == 1) exporting = true;
        else { exportShown = false; lastStatus = s; lastState = st; }  // finished: the result stays until the next change
    }
    if (!exporting && (s != lastStatus || st != lastState)) {
        lastStatus = s;
        lastState = st;
        statusLabel.setText(s, juce::dontSendNotification);
        statusLabel.setColour(juce::Label::textColourId, st == 3 ? juce::Colours::salmon : st == 1 ? juce::Colours::khaki : juce::Colours::lightgrey);
    }
    if (ser != lastSerial) {
        lastSerial = ser;
        updateSliderRanges();
        refreshSurface();
        refreshSources();
        refreshOutputs();
        refreshSpace();
    }
    if (tab == 2) sourceMixer.refresh();
    if (tab == 5 || energyView.isBusy()) energyView.update();
    if (outliner.isVisible()) refreshOutliner();
    const bool positioned = proc.apvts.getRawParameterValue("spatialDry")->load() >= 0.5f;
    mixLabel.setText("Dry / wet (%)",juce::dontSendNotification);
    refreshCreativeControls();
    if (tab == 4) {
        decayView.setData(proc.getTailDiagnostics());
        refreshTailSettings();
    }
    keepRoutingBtn.setToggleState(proc.keepRoutingEnabled(), juce::dontSendNotification);
    syncSliders();  // follow host automation
    navLockBtn.setToggleState(proc.navigationLocked(), juce::dontSendNotification);
    outlinerBtn.setToggleState(proc.outlinerVisible(), juce::dontSendNotification);
    const bool showTree = proc.outlinerVisible() && tab != 2 && tab != 4 && tab != 5;
    if (outliner.isVisible() != showTree) { resized(); if (showTree) refreshOutliner(); }
    repaint();
}

VerbEditor::View VerbEditor::makeView(const verb::Scene& sc, const double* lis) const {
    if (!autoFit) {  // free view: its own centre and zoom
        View fv;
        fv.area = canvas.reduced(14).toFloat();
        fv.scale = vScale;
        fv.minX = vCx - fv.area.getWidth() / (2 * vScale);
        fv.minY = vCy - fv.area.getHeight() / (2 * vScale);
        fv.rotated = faceUp && inPlan();
        fv.psi = viewPsi;
        return fv;
    }
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    const bool rot = faceUp && inPlan();
    View frameView;  // only for the frame conversion of the extents
    frameView.rotated = rot;
    frameView.psi = viewPsi;
    // extents in the map's frame (turned so that the listener's heading is up)
    auto add = [&](double x, double y) {
        double u, w;
        frameView.frame(x, y, u, w);
        x0 = std::min(x0, u); y0 = std::min(y0, w); x1 = std::max(x1, u); y1 = std::max(y1, w);
    };
    if (!inPlan()) {  // elevation: horizontal extent of everything, height from the floor to the ceiling
        auto addU = [&](double x, double y) { const double u = horiz(x, y); x0 = std::min(x0, u); x1 = std::max(x1, u); };
        for (auto& w : sc.walls) { addU(w.ax, w.ay); addU(w.bx, w.by); }
        for (auto* zl : {&sc.floorZones, &sc.ceilZones})
            for (auto& z : *zl) for (auto& p : z.poly) addU(p.first, p.second);
        for (int s = 0; s < (int)cfgCache.size(); ++s) addU(paramValue(s, 0), paramValue(s, 1));
        addU(lis[0], lis[1]);
        if (x1 < x0) { x0 = -5; x1 = 5; }
        x0 -= 1.5; x1 += 1.5;
        y0 = -0.6; y1 = std::max(sc.height, 1.0) + 0.6;
        View v;
        v.area = canvas.reduced(14).toFloat();
        v.scale = std::min(v.area.getWidth() / (x1 - x0), v.area.getHeight() / (y1 - y0));
        v.minX = x0 - (v.area.getWidth() / v.scale - (x1 - x0)) / 2;
        v.minY = y0 - (v.area.getHeight() / v.scale - (y1 - y0)) / 2;
        return v;
    }
    for (auto& w : sc.walls) { add(w.ax, w.ay); add(w.bx, w.by); }
    for (auto* zl : {&sc.floorZones, &sc.ceilZones})
        for (auto& z : *zl) for (auto& p : z.poly) add(p.first, p.second);
    for (int s = 0; s < (int)cfgCache.size(); ++s) add(paramValue(s, 0), paramValue(s, 1));
    add(lis[0], lis[1]);
    if (x1 < x0) { x0 = y0 = -5; x1 = y1 = 5; }
    const double pad = 1.5;
    x0 -= pad; y0 -= pad; x1 += pad; y1 += pad;
    View v;
    v.rotated = rot;
    v.psi = viewPsi;
    v.area = canvas.reduced(14).toFloat();
    v.scale = std::min(v.area.getWidth() / (x1 - x0), v.area.getHeight() / (y1 - y0));
    v.minX = x0 - (v.area.getWidth() / v.scale - (x1 - x0)) / 2;
    v.minY = y0 - (v.area.getHeight() / v.scale - (y1 - y0)) / 2;
    return v;
}

void VerbEditor::paint(juce::Graphics& g) {
    g.fillAll(kBg);
    g.setColour(skin::panel);  // the tool strip and the right-hand control panel sit on their own surfaces
    g.fillRect(getLocalBounds().withLeft(canvas.getRight() + 8).toFloat());
    g.fillRect(toolStrip.withTop(0).withBottom(getHeight()).toFloat());
    {   // section headers: a small spaced caption and a hairline after it
        const juce::Font hf = juce::Font(juce::FontOptions(10.5f, juce::Font::bold)).withExtraKerningFactor(0.14f);
        for (auto& h : headers[std::min(std::max(tab, 0), 5)]) {
            const juce::String t = h.second == "@SEL" ? selLabel.getText().toUpperCase() : h.second;
            juce::GlyphArrangement ga;
            ga.addLineOfText(hf, t, 0.f, 0.f);
            const float w = ga.getBoundingBox(0, -1, true).getWidth();
            g.setColour(skin::textDim);
            g.setFont(hf);
            g.drawText(t, h.first.withWidth((int)w + 6), juce::Justification::centredLeft);
            g.setColour(skin::line);
            g.fillRect((float)h.first.getX() + w + 12.f, (float)h.first.getCentreY(), (float)h.first.getWidth() - w - 12.f, 1.f);
        }
        g.setFont(juce::Font(juce::FontOptions(12.5f)));  // the header font has letter-spacing: never let it leak into the map's text
    }
    g.setColour(kGrid);
    g.fillRect(canvas.toFloat());
    if (tab == 4 || tab == 2 || tab == 5) return;
    double home[4];
    verb::Scene sc = proc.getDisplayScene(home);
    double lis[4];
    for (int k = 0; k < 4; ++k) lis[k] = paramValue(verbp::kListener, k);
    if (viewPsiSerial != proc.getLoadSerial() || relatchView) {  // the listener's heading is up when a room loads; then the map holds still while the listener turns
        viewPsi = lis[3] * verb::kPi / 180.0;
        viewPsiSerial = proc.getLoadSerial();
        relatchView = false;
    }
    if (!lockView) view = makeView(sc, lis);
    if (autoFit) {  // remember the fitted view: the free view starts from it
        vCx = view.minX + view.area.getWidth() / (2 * view.scale);
        vCy = view.minY + view.area.getHeight() / (2 * view.scale);
        vScale = view.scale;
    }

    g.saveState();
    g.reduceClipRegion(canvas);
    // grid: the spacing adapts to the zoom (about 24 px or more between lines)
    {
        static const double steps[] = {0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50, 100, 200, 500};
        double step = 500;
        for (double st : steps)
            if (st * view.scale >= 24.0) { step = st; break; }
        g.setColour(skin::gridLine);
        for (double u = std::floor(view.minX / step) * step; view.uToX(u) < view.area.getRight(); u += step) {  // in the map's own frame
            const float sx = view.uToX(u);
            if (sx >= view.area.getX()) g.drawVerticalLine((int)sx, view.area.getY(), view.area.getBottom());
        }
        for (double w = std::floor(view.minY / step) * step; view.vToY(w) > view.area.getY(); w += step) {
            const float sy = view.vToY(w);
            if (sy <= view.area.getBottom()) g.drawHorizontalLine((int)sy, view.area.getX(), view.area.getRight());
        }
        g.setColour(juce::Colours::grey);
        g.setFont(11.f);
        g.drawText(juce::String(step, step < 1 ? 1 : 0) + " m grid", (int)view.area.getRight() - 90, (int)view.area.getY() + 2, 88, 14, juce::Justification::right);
    }

    if (plane == Plane::Iso) {
        paint3D(g, sc, lis);
        g.restoreState();
        g.setColour(skin::textDim);
        g.setFont(juce::Font(juce::FontOptions(11.5f)));
        g.drawFittedText("3D: drag orbit | Shift/middle-drag pan | wheel zoom to cursor | F fit all, Shift+F fit selection | double-click centre / fit | Home reset",
                         canvas.getX() + 8, canvas.getBottom() - 34, canvas.getWidth() - 16, 30, juce::Justification::bottomLeft, 2);
        return;
    }
    if (!inPlan()) {
        paintElevation(g, sc, lis);
        g.restoreState();
        g.setColour(juce::Colours::grey);
        g.setFont(12.f);
        g.drawText("Height " + juce::String(sc.height, 1) + " m | drag sources/listener to change position and height | drag a wall's top/bottom edge | click the floor or ceiling line | wheel: zoom",
                   canvas.getX() + 8, canvas.getBottom() - 20, canvas.getWidth() - 16, 16, juce::Justification::left);
        return;
    }
    // floor and ceiling zones: tinted regions (floor solid, ceiling dashed outline; the layer of the selected tool/zone is stronger)
    for (int pass = 0; pass < 2; ++pass) {
        const bool ceiling = pass == 1;
        const auto& zl = ceiling ? sc.ceilZones : sc.floorZones;
        const bool active = ceiling == zoneLayerCeiling;
        for (size_t i = 0; i < zl.size(); ++i) {
            if (zl[i].poly.size() < 3 || zl[i].editor.hidden || layerMode[zoneLayer(zl[i], ceiling)] == 2) continue;
            juce::Path path;
            juce::Point<float> centre;
            for (size_t k = 0; k < zl[i].poly.size(); ++k) {
                const auto p = view.toScreen(zl[i].poly[k].first, zl[i].poly[k].second);
                if (k == 0) path.startNewSubPath(p); else path.lineTo(p);
                centre += p;
            }
            path.closeSubPath();
            centre /= (float)zl[i].poly.size();
            const int mat = zl[i].mat;
            const juce::Colour c = mat >= 0 && mat < (int)sc.mats.size()
                                       ? juce::Colour(verb::surfaceClasses()[(size_t)std::min(std::max(sc.mats[(size_t)mat].cls, 0), (int)verb::SC_Custom)].argb)
                                       : juce::Colours::black;
            const bool sel = isSurfaceSelected({ceiling ? 5 : 4, (int)i});
            g.setColour(c.withAlpha(mat < 0 ? 0.35f : (active ? 0.24f : 0.09f)));
            g.fillPath(path);
            g.setColour(sel ? kSel : c.withAlpha(active ? 0.9f : 0.4f));
            if (ceiling) {
                const float dash[2] = {6.f, 4.f};
                juce::Path dashed;
                juce::PathStrokeType(sel ? 1.8f : 1.f).createDashedStroke(dashed, path, dash, 2);
                g.fillPath(dashed);
            } else {
                g.strokePath(path, juce::PathStrokeType(sel ? 1.8f : 1.f));
            }
            if (active || sel) {
                g.setColour(sel ? kSel : juce::Colours::lightgrey.withAlpha(0.8f));
                g.setFont(11.f);
                g.drawText(juce::String(ceiling ? "ceiling " : "floor ") + (mat < 0 ? juce::String("opening") : juce::String(sc.mats[(size_t)mat].name).replaceCharacter('_', ' ')) +
                               (zl[i].z >= 0 ? " @ " + juce::String(zl[i].z, 2) + " m" : juce::String()),
                           (int)centre.x - 60, (int)centre.y - 7, 120, 14, juce::Justification::centred);
            }
            if (sel) {
                g.setColour(kSel);
                for (auto& p : zl[i].poly) { const auto sp = view.toScreen(p.first, p.second); g.fillEllipse(sp.x - 5, sp.y - 5, 10, 10); }
            }
        }
    }
    if (!zonePts.empty()) {  // the zone being drawn
        g.setColour(kSel.withAlpha(0.9f));
        for (size_t k = 0; k + 1 < zonePts.size(); ++k)
            g.drawLine({view.toScreen(zonePts[k].x, zonePts[k].y), view.toScreen(zonePts[k + 1].x, zonePts[k + 1].y)}, 2.f);
        const auto last = view.toScreen(zonePts.back().x, zonePts.back().y);
        g.setColour(kSel.withAlpha(0.45f));
        g.drawLine({last, hoverPos}, 1.5f);
        if (zonePts.size() >= 3) g.drawLine({hoverPos, view.toScreen(zonePts[0].x, zonePts[0].y)}, 1.f);
        g.setColour(kSel);
        for (auto& p : zonePts) { const auto sp = view.toScreen(p.x, p.y); g.fillEllipse(sp.x - 4, sp.y - 4, 8, 8); }
    }
    // walls: warm tint = absorbent, dashed blue = lets sound through (doorway, window, curtain, partition)
    for (size_t i = 0; i < sc.walls.size() && layerMode[LayerWalls] != 2; ++i) {
        const auto& w = sc.walls[i];
        if (w.editor.hidden) continue;
        double t = 0;
        juce::Colour classColour = kWall;
        if (w.mat >= 0 && w.mat < (int)sc.mats.size()) {
            t = meanOf(sc.mats[(size_t)w.mat].tau);
            classColour = juce::Colour(verb::surfaceClasses()[(size_t)std::min(std::max(sc.mats[(size_t)w.mat].cls, 0), (int)verb::SC_Custom)].argb);
        }
        const bool sel = wallSelected((int)i);
        const auto p0 = view.toScreen(w.ax, w.ay), p1 = view.toScreen(w.bx, w.by);
        juce::Colour c = classColour;  // the colour tells the class of the surface (see the Surfaces tab)
        if (sel) c = kSel;
        if (t > 0.02) {  // dashed = lets sound through (the more it passes, the fainter)
            const float dash[2] = {9.f, 6.f};
            g.setColour(sel ? kSel : classColour.withAlpha(0.45f + 0.55f * (float)(1.0 - std::min(1.0, t))));
            g.drawDashedLine(juce::Line<float>(p0, p1), dash, 2, sel ? 2.4f : 1.5f);
        } else {
            const bool partial = w.z0 > 0.001 || w.z1 < sc.height - 1e-6;  // not floor to ceiling: sound passes over/under it
            g.setColour(partial && !sel ? c.withAlpha(0.6f) : c);
            g.drawLine({p0, p1}, sel ? 2.4f : (partial ? 1.f : 1.6f));
        }
        if (sel) {
            g.setColour(kSel);
            g.fillEllipse(p0.x - 5, p0.y - 5, 10, 10);
            g.fillEllipse(p1.x - 5, p1.y - 5, 10, 10);
            if (w.z0 > 0.001 || w.z1 < sc.height - 1e-6) {  // vertical extent of a partial wall
                g.setColour(kSel);
                g.setFont(12.f);
                g.drawText(juce::String(w.z0, 2) + " - " + juce::String(std::min(w.z1, sc.height), 2) + " m", (int)((p0.x + p1.x) / 2) - 40, (int)((p0.y + p1.y) / 2) - 18, 80, 14, juce::Justification::centred);
            }
        }
    }
    if (dragMode == DragMode::Box) {  // the rubber band of the box-select tool
        const auto rb = juce::Rectangle<float>(boxStart, boxEnd);
        g.setColour(skin::accent.withAlpha(0.10f));
        g.fillRect(rb);
        g.setColour(skin::accentHi.withAlpha(0.8f));
        g.drawRect(rb, 1.f);
    }
    if (dragMode == DragMode::NewWall) {
        g.setColour(kSel.withAlpha(0.8f));
        g.drawLine({view.toScreen(addStart.x, addStart.y), view.toScreen(addEnd.x, addEnd.y)}, 2.f);
    }
    if (showClutter.getToggleState() && sc.clutter.count > 0) {  // the seeded half-obstacles that fill the space
        const verb::Scene eff = verb::withClutter(sc, 128);
        g.setColour(juce::Colour(verb::surfaceClasses()[verb::SC_Furniture].argb).withAlpha(0.55f));
        for (size_t i = sc.walls.size(); i < eff.walls.size(); ++i)
            g.drawLine({view.toScreen(eff.walls[i].ax, eff.walls[i].ay), view.toScreen(eff.walls[i].bx, eff.walls[i].by)}, 1.6f);
    }

    // the output layout's virtual microphones around the listener (schematic, or to scale when asked)
    {
        (void)home;
        const auto ocfg = proc.getOutputCfg();
        const auto effLay = (verb::Layout)proc.effectiveLayout();
        const double ly = lis[3] * verb::kPi / 180.0, c2 = std::cos(ly), s2 = std::sin(ly);
        const bool toScale = showMic.getToggleState();
        const double micR = toScale ? std::max(0.005, ocfg.radius) : 0.45;
        const bool spacedArray = effLay == verb::Layout::DeccaTree
            || (effLay == verb::Layout::SpacedAB && ocfg.micPattern != (int)verb::MicPattern::HumanEars);
        if (toScale && !spacedArray) {
            const auto cp = view.toScreen(lis[0], lis[1]);
            const float rpx = (float)(micR * view.scale);
            g.setColour(kLis.withAlpha(0.35f));
            g.drawEllipse(cp.x - rpx, cp.y - rpx, 2 * rpx, 2 * rpx, 1.f);
        }
        auto arr = verb::makeReceiverArray(effLay, {0, 0, 0}, micR, std::max(1, proc.numOutputChannels()), ocfg.receiverArrayOptions());
        if (!verb::isAmbisonicLayout(effLay))
            verb::applyMicPattern(arr, (verb::MicPattern)ocfg.micPattern, ocfg.radius);  // human ears: the capsules move to the ears
        auto screenOf = [&](const verb::Transducer& tr) {
            return view.toScreen(lis[0] + tr.pos.x * c2 - tr.pos.y * s2, lis[1] + tr.pos.x * s2 + tr.pos.y * c2);
        };
        if (effLay == verb::Layout::DeccaTree && arr.size() == 3) {
            const auto pL = screenOf(arr[0]), pR = screenOf(arr[1]), pC = screenOf(arr[2]);
            g.setColour(kLis.withAlpha(0.45f));
            g.drawLine({pL, pC}, 1.f);
            g.drawLine({pC, pR}, 1.f);
            g.drawLine({pR, pL}, 1.f);
        } else if (effLay == verb::Layout::SpacedAB && arr.size() == 2 && ocfg.micPattern != (int)verb::MicPattern::HumanEars) {
            g.setColour(kLis.withAlpha(0.45f));
            g.drawLine({screenOf(arr[0]), screenOf(arr[1])}, 1.f);
        }
        for (auto& r : arr) {
            if (r.gainDb < -100) continue;  // LFE placeholder
            const auto p = screenOf(r);
            const double az = (r.azimuthDeg + lis[3]) * verb::kPi / 180.0;
            g.setColour((r.elevationDeg > 0 ? skin::gold : kLis).withAlpha(0.6f));
            const auto dv = view.dir(az);
            g.drawLine({p, {p.x + 14.f * dv.x, p.y + 14.f * dv.y}}, 1.5f);
            g.fillEllipse(p.x - 2.5f, p.y - 2.5f, 5.f, 5.f);
        }
    }
    for(int o=0;o<=verbp::kMaxSources;++o){auto p=proc.getMovementPath(o);if(p.points.size()<2)continue;verbp::CompiledPath t;t.build(p);g.setColour(o==verbp::kListener?kLis:srcColour(o));
        for(size_t i=1;i<t.points.size();++i)g.drawLine({view.toScreen(t.points[i-1][0],t.points[i-1][1]),view.toScreen(t.points[i][0],t.points[i][1])},1.4f);
        auto q=t.evaluate(proc.apvts.getRawParameterValue(VerbProcessor::pathParamId(o))->load());auto v=view.toScreen(q[0],q[1]);g.drawEllipse(v.x-5,v.y-5,10,10,2.f);}
    auto drawObj = [&](int obj, juce::Colour c, const juce::String& label, double az) {
        const auto p = view.toScreen(paramValue(obj, 0), paramValue(obj, 1));
        const bool sel = selKind == SelKind::Object && obj == selected;
        const float r = sel ? 6.f : 5.f;
        g.setColour(c.withAlpha(sel ? 0.22f : 0.14f));
        g.fillEllipse(p.x - r * 2.2f, p.y - r * 2.2f, r * 4.4f, r * 4.4f);
        g.setColour(c);
        g.fillEllipse(p.x - r, p.y - r, 2 * r, 2 * r);
        if (sel) { g.setColour(c.withAlpha(0.9f)); g.drawEllipse(p.x - r - 3, p.y - r - 3, 2 * r + 6, 2 * r + 6, 1.f); }
        const double a = az * verb::kPi / 180.0;
        g.setColour(c);
        const auto dv = view.dir(a);
        g.drawLine({{p.x + (r + 1.f) * dv.x, p.y + (r + 1.f) * dv.y}, {p.x + 22.f * dv.x, p.y + 22.f * dv.y}}, 1.2f);
        g.setColour(sel ? skin::text : skin::textMid);
        g.setFont(juce::Font(juce::FontOptions(12.f)));
        g.drawText(label, (int)p.x - 40, (int)p.y + 11, 80, 15, juce::Justification::centred);
    };
    for (int s = 0; s < (int)cfgCache.size(); ++s) {
        const verbp::SourceCfg& c = cfgCache[(size_t)s];
        const double az = paramValue(s, 3), x = paramValue(s, 0), y = paramValue(s, 1);
        const juce::Colour col = srcColour(s);  // one colour per source: its centre and all its channel points
        if (c.effectiveChannels() > 1 && !c.sum) {  // the channels of a multichannel source
            const double ca = std::cos(az * verb::kPi / 180.0), sa = std::sin(az * verb::kPi / 180.0);
            for (int ch = 0; ch < c.effectiveChannels(); ++ch) {
                if (ch == c.lfeChannel()) continue;
                float ox, oy;
                if (c.freePoints && ch < (int)c.ox.size() && ch < (int)c.oy.size()) { ox = c.ox[(size_t)ch]; oy = c.oy[(size_t)ch]; }
                else verbp::layoutOffset(c, ch, ox, oy);
                const auto p = view.toScreen(x + ca * ox - sa * oy, y + sa * ox + ca * oy);
                const auto cp = view.toScreen(x, y);
                g.setColour(col.withAlpha(0.35f));
                g.drawLine({cp, p}, 1.f);
                g.setColour(col);
                g.fillEllipse(p.x - 3.5f, p.y - 3.5f, 7.f, 7.f);
                if (c.freePoints) {  // draggable: show the channel number
                    g.setColour(juce::Colours::black.withAlpha(0.8f));
                    g.setFont(10.f);
                    g.drawText(juce::String(ch + 1), (int)p.x - 6, (int)p.y - 6, 12, 12, juce::Justification::centred);
                }
            }
        }
        drawObj(s, col, juce::String(c.name), az);
    }
    drawObj(verbp::kListener, kLis, "Listener", lis[3]);
    g.restoreState();

    g.setColour(skin::textDim);
    g.setFont(juce::Font(juce::FontOptions(11.5f)));
    g.drawText("Height " + juce::String(sc.height, 1) + " m  |  " + juce::String((int)sc.walls.size()) + " walls  |  dashed = sound passes through  |  Shift+click: add walls to the selection  |  wheel: zoom  |  drag empty space: pan  |  click again: next surface under the cursor  |  right click: aim",
               canvas.getX() + 8, canvas.getBottom() - 20, canvas.getWidth() - 16, 16, juce::Justification::left);
    paintInputMeters(g);
}

// One bar per input channel of the host (numbered as the host numbers them, from 1), coloured like the source that
// reads the channel, so a wrong send / pin mapping is visible at a glance.
void VerbEditor::paintInputMeters(juce::Graphics& g) {
    const int nIn = std::min(proc.hostInputChannels(), verbp::kMaxInputChannels);
    if (!proc.inputMetersEnabled() || nIn <= 2 || canvas.getWidth() < 200) return;
    std::vector<int> owner((size_t)nIn, -1);
    for (int s = 0; s < (int)cfgCache.size(); ++s) {
        const auto& c = cfgCache[(size_t)s];
        for (int q = 0; q < c.effectiveChannels(); ++q)
            if (c.firstIn + q < nIn) owner[(size_t)(c.firstIn + q)] = s;
    }
    const float x0 = (float)canvas.getX() + 8.f, w = (float)canvas.getWidth() - 16.f, y1 = (float)canvas.getBottom() - 34.f, h = 30.f;
    const float bw = w / (float)nIn;
    g.setFont(juce::Font(juce::FontOptions(8.5f)));
    for (int ch = 0; ch < nIn; ++ch) {
        const float pk = proc.inputPeak(ch);
        const float db = pk > 1e-5f ? 20.f * std::log10(pk) : -100.f;
        const float lvl = juce::jlimit(0.f, 1.f, (db + 60.f) / 60.f);
        const juce::Colour col = owner[(size_t)ch] >= 0 ? srcColour(owner[(size_t)ch]) : juce::Colours::grey;
        const float bx = x0 + bw * (float)ch;
        g.setColour(col.withAlpha(0.10f));
        g.fillRect(bx + 1.f, y1 - h, bw - 2.f, h);
        g.setColour(col.withAlpha(owner[(size_t)ch] >= 0 ? 0.9f : 0.5f));
        g.fillRect(bx + 1.f, y1 - h * lvl, bw - 2.f, h * lvl);
        g.setColour(skin::textDim);
        if (bw >= 14.f || ch % 2 == 0) g.drawText(juce::String(ch + 1), (int)bx - 2, (int)y1 + 1, (int)bw + 4, 10, juce::Justification::centred);
    }
}

void VerbEditor::resized() {
    for (auto& h : headers) h.clear();
    // a section header: a small caption with a hairline after it; the text "@SEL" is the selected object's name
    auto header = [&](int page, juce::Rectangle<int>& a, const juce::String& t, int gap = 8) {
        a.removeFromTop(gap);
        headers[page].push_back({a.removeFromTop(14), t});
        a.removeFromTop(4);
    };
    auto b = getLocalBounds();
    auto panel = b.removeFromRight(kPanelW).reduced(16, 14);
    auto strip = b.removeFromLeft(54).reduced(7, 10);  // the tool strip, like a 3D editor
    auto viewBar = b.removeFromTop(36).reduced(8, 5);
    auto mapArea = b.reduced(8);
    const bool showTree = proc.outlinerVisible() && tab != 2 && tab != 4 && tab != 5;
    outliner.setVisible(showTree);
    if (showTree) { outliner.setBounds(mapArea.removeFromLeft(220)); mapArea.removeFromLeft(6); }
    canvas = mapArea;
    toolStrip = juce::Rectangle<int>(0, 0, 54, getHeight());
    {
        int lx = canvas.getX() + 8;
        for (int i = 0; i < 4; ++i) {
            const int w = std::min(layerMode[i] == 0 ? 74 : 112, std::max(42, (canvas.getWidth() - 28) / 4));
            layerBtn[i].setBounds(lx, canvas.getY() + 6, w, 22);
            lx += w + 4;
        }
    }
    frameAllBtn.setBounds(canvas.getX() + 8, canvas.getY() + 6, 76, 22);
    frameSelBtn.setBounds(canvas.getX() + 8 + 80, canvas.getY() + 6, 84, 22);
    auto place = [&](std::initializer_list<juce::Component*> group) {
        for (auto* t : group) { t->setBounds(strip.removeFromTop(40).reduced(0, 2)); }
        strip.removeFromTop(10);
    };
    place({&toolMove, &toolBox});
    place({&toolAdd, &toolFloorZone, &toolCeilZone});
    place({&toolDelete, &toolUndo});
    place({&toolClear});
    autoViewBtn.setBounds(viewBar.removeFromRight(90));
    navLockBtn.setBounds(viewBar.removeFromRight(82));
    viewBar.removeFromRight(8);
    outlinerBtn.setBounds(viewBar.removeFromRight(74));
    for (auto* t : {&viewTop, &viewFront, &viewSide, &viewIso}) { t->setBounds(viewBar.removeFromLeft(54)); viewBar.removeFromLeft(2); }
#if VERB_WEB_UI_ENABLED
    newUiBtn.setBounds(2, getHeight() - 32, 50, 22);  // bottom of the tool strip: below every tool at every window size
    newUiNote.setBounds(viewBar.reduced(6, 0));        // the free middle of the view bar; never moves another control
#endif

    {
        auto row = panel.removeFromTop(28);
        exportOptsBtn.setBounds(row.removeFromRight(22));
        exportBtn.setBounds(row.removeFromRight(66));
        row.removeFromRight(4);
        saveRoomBtn.setBounds(row.removeFromRight(80));
        row.removeFromRight(4);
        roomBox.setBounds(row);
    }
    panel.removeFromTop(6);
    statusLabel.setBounds(panel.removeFromTop(34));
    panel.removeFromTop(2);
    {
        auto row = panel.removeFromTop(28);
        const int w = row.getWidth() / 6;
        tabObjects.setBounds(row.removeFromLeft(w));
        tabSurfaces.setBounds(row.removeFromLeft(w));
        tabSpace.setBounds(row.removeFromLeft(w));
        tabMix.setBounds(row.removeFromLeft(w));
        tabDecay.setBounds(row.removeFromLeft(w));
        tabEnergy.setBounds(row);
    }
    panel.removeFromTop(8);

    decayView.setBounds(canvas);
    sourceMixer.setBounds(canvas);
    energyView.setBounds(canvas);
    energyView.controlsPanel().setBounds(panel); energyView.layoutControls();
    // objects: source list + setup, then the position sliders
    {
        auto a = panel;
        auto top = a.removeFromTop(26);
        removeSourceBtn.setBounds(top.removeFromRight(72));
        top.removeFromRight(4);
        addSourceBtn.setBounds(top.removeFromRight(72));
        top.removeFromRight(4);
        sourceBox.setBounds(top);
        const bool src = uiIsSource;
        if (src) header(0, a, "SETUP", 8);
        else a.removeFromTop(6);
        auto labeled = [&](juce::Label& l, juce::Component& c, int h = 24, int lw = 120) {
            auto r = src ? a.removeFromTop(h) : juce::Rectangle<int>();  // a listener has no source rows: no gap
            l.setBounds(src ? r.removeFromLeft(lw) : juce::Rectangle<int>());
            c.setBounds(src ? r : juce::Rectangle<int>());
            a.removeFromTop(src ? 3 : 0);
        };
        labeled(nameLabel, nameEdit);
        labeled(formatLabel, formatBox);
        if (uiRing) labeled(chLabel, chBox);
        else { chLabel.setBounds({}); chBox.setBounds({}); }
        labeled(firstInLabel, firstInBox);
        if (uiMulti) { auto r = a.removeFromTop(24); sumToggle.setBounds(src ? r : juce::Rectangle<int>()); a.removeFromTop(src ? 3 : 0); }
        else sumToggle.setBounds({});
        if (uiMulti && uiSpread) { auto r = a.removeFromTop(24); freeToggle.setBounds(src ? r : juce::Rectangle<int>()); a.removeFromTop(src ? 3 : 0); }
        else freeToggle.setBounds({});
        if (uiMulti && uiSpread) {
            auto r = a.removeFromTop(24);
            spreadRow.label.setBounds(src ? r.removeFromLeft(100) : juce::Rectangle<int>());
            spreadRow.slider.setBounds(src ? r : juce::Rectangle<int>());
            a.removeFromTop(3);
        } else { spreadRow.label.setBounds({}); spreadRow.slider.setBounds({}); }
        {
            auto r = src ? a.removeFromTop(24) : juce::Rectangle<int>();
            patternRow.label.setBounds(src ? r.removeFromLeft(100) : juce::Rectangle<int>());
            patternRow.slider.setBounds(src ? r : juce::Rectangle<int>());
            a.removeFromTop(src ? 3 : 0);
        }
        {
            auto r = src ? a.removeFromTop(24) : juce::Rectangle<int>();
            srcGainLabel.setBounds(src ? r.removeFromLeft(120) : juce::Rectangle<int>());
            srcGainSlider.setBounds(src ? r : juce::Rectangle<int>());
            a.removeFromTop(src ? 3 : 0);
        }
        const bool compactH = getHeight() < 680;
        infoLabel.setBounds(src ? a.removeFromTop(compactH ? 30 : 44) : juce::Rectangle<int>());
        keepRoutingBtn.setBounds(a.removeFromTop(24));
        a.removeFromTop(compactH ? 2 : 4);
        header(0, a, "@SEL", src ? (compactH ? 2 : 6) : 2);
        selLabel.setBounds({});
        for (int k = 0; k < 4; ++k) {
            sliderLabels[(size_t)k].setBounds(a.removeFromTop(compactH ? 14 : 16));
            sliders[(size_t)k].setBounds(a.removeFromTop(compactH ? 21 : 24));
            a.removeFromTop(compactH ? 2 : 4);
        }
        auto layoutPathRow = [&](juce::Rectangle<int>& area) {
            auto pr = area.removeFromTop(24);
            pathShapeBox.setBounds(pr.removeFromLeft(96));
            pr.removeFromLeft(4);
            pathRadiusSlider.setBounds(pr.removeFromLeft(78));
            pr.removeFromLeft(4);
            pathApplyBtn.setBounds(pr.removeFromLeft(52));
            pr.removeFromLeft(4);
            pathEndlessBtn.setBounds(pr);
            area.removeFromTop(compactH ? 3 : 4);
            auto wr = area.removeFromTop(24);
            pathWanderBtn.setBounds(wr.removeFromLeft(78));
            wr.removeFromLeft(4);
            pathWanderReseedBtn.setBounds(wr.removeFromRight(60));
            wr.removeFromRight(4);
            pathWanderAmpSlider.setBounds(wr);
            area.removeFromTop(compactH ? 3 : 4);
        };
        if (selected == verbp::kListener) {  // output configuration of the listener
            const int effLay = proc.effectiveLayout();
            const bool ambisonic = verb::isAmbisonicLayout((verb::Layout)effLay);
            const bool decca = effLay == (int)verb::Layout::DeccaTree;
            const bool spacedAb = effLay == (int)verb::Layout::SpacedAB;
            const bool ears = proc.getOutputCfg().micPattern == (int)verb::MicPattern::HumanEars;
            header(0, a, "OUTPUT", 8);
            layoutLabel.setBounds(a.removeFromTop(16));
            layoutBox.setBounds(a.removeFromTop(26));
            a.removeFromTop(6);
            auto placeRow = [&](Row& r) {
                auto rr = a.removeFromTop(22);
                r.label.setBounds(rr.removeFromLeft(86));
                r.slider.setBounds(rr);
                a.removeFromTop(2);
            };
            auto clearRow = [](Row& r) { r.label.setBounds({}); r.slider.setBounds({}); };
            clearRow(radiusRow); clearRow(deccaSpacingRow); clearRow(deccaFwdRow); clearRow(deccaTrimRow); clearRow(abSpacingRow);
            if (ambisonic) {
                ambisonicsNormLabel.setBounds(a.removeFromTop(16));
                ambisonicsNormBox.setBounds(a.removeFromTop(24));
                a.removeFromTop(4);
                ambisonicsLevelLabel.setBounds(a.removeFromTop(16));
                ambisonicsLevelBox.setBounds(a.removeFromTop(24));
            } else {
                micLabel.setBounds(a.removeFromTop(16));
                micBox.setBounds(a.removeFromTop(26));
                a.removeFromTop(6);
                if (decca) {
                    placeRow(deccaSpacingRow);
                    placeRow(deccaFwdRow);
                    placeRow(deccaTrimRow);
                } else if (spacedAb) {
                    placeRow(abSpacingRow);
                    if (ears) placeRow(radiusRow);
                } else {
                    placeRow(radiusRow);
                }
            }
            a.removeFromTop(4);
            showMic.setBounds(a.removeFromTop(24));
            a.removeFromTop(4);
            layoutPathRow(a);
            outInfoLabel.setBounds(a.removeFromTop(compactH ? 56 : 82));
        } else {
            layoutPathRow(a);
            for (auto* c : std::initializer_list<juce::Component*>{&layoutBox, &layoutLabel, &micBox, &micLabel, &outInfoLabel,
                                                                   &radiusRow.label, &radiusRow.slider,
                                                                   &deccaSpacingRow.label, &deccaSpacingRow.slider,
                                                                   &deccaFwdRow.label, &deccaFwdRow.slider,
                                                                   &deccaTrimRow.label, &deccaTrimRow.slider,
                                                                   &abSpacingRow.label, &abSpacingRow.slider, &showMic}) c->setBounds({});
        }
    }
    // surfaces
    {
        auto a = panel;
        surfTitle.setBounds(a.removeFromTop(26));
        auto r = a.removeFromTop(26);
        selFloor.setBounds(r.removeFromLeft(r.getWidth() / 2 - 3));
        r.removeFromLeft(6);
        selCeiling.setBounds(r);
        a.removeFromTop(2);
        if (selKind == SelKind::Ceiling || selKind == SelKind::CeilZone) { openSky.setBounds(a.removeFromTop(24)); a.removeFromTop(2); }
        else openSky.setBounds({});
        header(1, a, "MATERIAL", 4);
        presetLabel.setBounds({});
        presetBox.setBounds(a.removeFromTop(24));
        a.removeFromTop(3);
        classLabel.setBounds({});
        classBox.setBounds(a.removeFromTop(24));
        auto layoutRow = [&](Row& row) {  // compact rows: the Surfaces page has the most controls
            auto rr = a.removeFromTop(20);
            row.label.setBounds(rr.removeFromLeft(112));
            row.slider.setBounds(rr);
        };
        header(1, a, "ABSORPTION");
        for (auto& row : absRows) layoutRow(row);
        header(1, a, "SCATTERING");
        for (auto& row : scRows) layoutRow(row);
        header(1, a, "TRANSMISSION");
        layoutRow(passRow);
        for (auto& row : tlRows) layoutRow(row);
        header(1, a, "EXTENT");
        if (selKind == SelKind::FloorZone || selKind == SelKind::CeilZone) {  // a zone has a plate height instead of a wall extent
            layoutRow(zoneZRow);
            wallBotRow.label.setBounds({}); wallBotRow.slider.setBounds({}); wallTopRow.label.setBounds({}); wallTopRow.slider.setBounds({});
        } else {
            layoutRow(wallBotRow);
            layoutRow(wallTopRow);
            zoneZRow.label.setBounds({}); zoneZRow.slider.setBounds({});
        }
        layoutRow(heightRow);
        header(1, a, "ROOM SCALE");
        {
            auto rr = a.removeFromTop(24);
            scaleRoomBtn.setBounds(rr.removeFromRight(84));
            rr.removeFromRight(6);
            scaleRow.label.setBounds(rr.removeFromLeft(100));
            scaleRow.slider.setBounds(rr);
        }
        a.removeFromTop(4);
        scaleObjects.setBounds(a.removeFromTop(24));
    }
    // space: air and clutter
    {
        auto a = panel;
        auto layoutRow = [&](Row& row) {
            auto rr = a.removeFromTop(22);
            row.label.setBounds(rr.removeFromLeft(112));
            row.slider.setBounds(rr);
            a.removeFromTop(1);
        };
        header(3, a, "AIR AND SURFACES", 2);
        layoutRow(tempRow);
        layoutRow(humRow);
        layoutRow(roughRow);
        diffToggle.setBounds(a.removeFromTop(24));
        a.removeFromTop(2);
        airInfo.setBounds(a.removeFromTop(34));
        header(3, a, "CLUTTER");
        {
            auto rr = a.removeFromTop(24);
            clutterMatLabel.setBounds(rr.removeFromLeft(112));
            clutterMatBox.setBounds(rr);
            a.removeFromTop(2);
        }
        layoutRow(cntRow);
        layoutRow(minLenRow);
        layoutRow(maxLenRow);
        layoutRow(tlMinRow);
        layoutRow(tlMaxRow);
        layoutRow(hMinRow);
        layoutRow(hMaxRow);
        {
            auto rr = a.removeFromTop(24);
            seedLabel.setBounds(rr.removeFromLeft(112));
            randomizeBtn.setBounds(rr.removeFromRight(86));
            rr.removeFromRight(4);
            seedSlider.setBounds(rr);
            a.removeFromTop(4);
        }
        showClutter.setBounds(a.removeFromTop(24));
        showMeters.setBounds(a.removeFromTop(24));
        a.removeFromTop(4);
        clutterInfo.setBounds(a.removeFromTop(56));
        versionLabel.setBounds(a.removeFromTop(18));
        a.removeFromTop(4);
        {  // 0.6 echo portals: a fixed 54 px block reserved BEFORE the zone list, which takes (and may hide into) what is left
            auto r1 = a.removeFromTop(24);
            portalLabel.setBounds(r1.removeFromLeft(52));
            portalTypeLabel.setBounds(r1.removeFromRight(66));
            r1.removeFromRight(4);
            portalBox.setBounds(r1);
            a.removeFromTop(2);
            auto r2 = a.removeFromTop(24);
            portalEnabled.setBounds(r2.removeFromLeft(86));
            portalLevelRow.label.setBounds(r2.removeFromLeft(74));
            portalLevelRow.slider.setBounds(r2);
            a.removeFromTop(4);
        }
        zoneListPanel.setBounds(a.getHeight() >= 60 ? a : juce::Rectangle<int>{});
    }
    // mix
    {
        auto a = panel;
        header(2, a, "MIX", 2);
        auto modeRow = a.removeFromTop(24);
        modeBox.setBounds(modeRow.removeFromLeft(108));
        motionButton.setBounds(modeRow.removeFromLeft(78));
        motionStatus.setBounds(modeRow);
        a.removeFromTop(3);
        positionedDry.setBounds(a.removeFromTop(22));
        auto row = [&](juce::Label& label, juce::Slider& slider) {
            auto r = a.removeFromTop(24); label.setBounds(r.removeFromLeft(112)); slider.setBounds(r);
        };
        row(mixLabel,mixSlider); row(gainLabel,gainSlider); row(tailLabel,tailSlider);
        row(earlyLabel,earlySlider); row(diffLabel,diffSlider); row(dopplerLabel,dopplerSlider);
        row(absorptionLabel,absorptionSlider);
        for (int g=0;g<3;++g) row(decayLabels[g],decaySliders[g]);
        auto target = a.removeFromTop(26);
        targetLabel.setBounds(target.removeFromLeft(110)); targetInput.setBounds(target.removeFromLeft(60));
        targetApply.setBounds(target.removeFromLeft(68)); targetCancel.setBounds(target);
        targetResult.setBounds(a.removeFromTop(20));
        soloLabel.setBounds(a.removeFromTop(20));
        auto soloRow = a.removeFromTop(28);
        soloDirect.setBounds(soloRow.removeFromLeft(100));
        soloEarly.setBounds(soloRow.removeFromLeft(100));
        soloTail.setBounds(soloRow);
    }
    {
        auto a = panel;
        header(4, a, "TAIL QUALITY", 2);
        auto selectors = a.removeFromTop(46);
        auto quality = selectors.removeFromLeft((selectors.getWidth() - 8) / 2);
        selectors.removeFromLeft(8);
        qualityLabel.setBounds(quality.removeFromTop(18));
        qualityBox.setBounds(quality);
        cpuModeLabel.setBounds(selectors.removeFromTop(18));
        cpuModeBox.setBounds(selectors);
        a.removeFromTop(12);
        rayRow.label.setBounds(a.removeFromTop(18));
        rayRow.slider.setBounds(a.removeFromTop(28)); a.removeFromTop(8);
        adaptiveTail.setBounds(a.removeFromTop(26)); a.removeFromTop(12);
        qualityInfo.setBounds(a.removeFromTop(190));
    }
}

void VerbEditor::refreshTailSettings() {
    const auto settings = proc.getTailSettings();
    const bool old = updatingUI; updatingUI = true;
    if (!rayRow.slider.isMouseButtonDown()) rayRow.slider.setValue(settings.rays, juce::dontSendNotification);
    adaptiveTail.setToggleState(settings.adaptive, juce::dontSendNotification);
    const int id = settings.rays == 12000 ? 1 : settings.rays == 48000 ? 2 : settings.rays == 192000 ? 3 : 4;
    qualityBox.setSelectedId(id, juce::dontSendNotification);
    cpuModeBox.setSelectedId(static_cast<int>(proc.getEcoMode()) + 1, juce::dontSendNotification);
    updatingUI = old;
    auto d = proc.getTailDiagnostics();
    juce::String info = "Higher quality takes longer to load. The current room keeps playing while a new tail is built.";
    if (d) {
        if (d->baseRays != settings.rays || d->adaptive != settings.adaptive) info += "\n\nUpdating quality...";
        info += "\n\nRays in current model: " + juce::String(d->raysUsed);
        info += "\nLimit: " + juce::String(d->rayLimit);
        info += d->shared ? " (shared budget)" : " (all sources)";
        if (d->needsMoreRays) info += d->adaptive ? "\nBudget reached; part of the decay is estimated." : "\nSparse statistics; adaptive rays can refine this tail.";
        info += "\n\nGraph: modeled tail energy, averaged over sources and receivers. RT60 is an estimate, not a room measurement.";
    }
    qualityInfo.setText(info, juce::dontSendNotification);
}

// ---------- mouse ----------
juce::Point<double> VerbEditor::snapWorld(const juce::MouseEvent& e, const verb::Scene& sc, bool excludeDragged) const {
    double x, y;
    view.toWorld(e.position, x, y);
    float best = 10.f;
    bool found = false;
    juce::Point<double> res;
    for (size_t i = 0; i < sc.walls.size(); ++i) {
        if (sc.walls[i].editor.hidden || layerMode[LayerWalls] == 2) continue;
        for (int end = 0; end < 2; ++end) {
            if (excludeDragged && std::find(dragEnds.begin(), dragEnds.end(), std::make_pair((int)i, end)) != dragEnds.end()) continue;
            const double px = end ? sc.walls[i].bx : sc.walls[i].ax, py = end ? sc.walls[i].by : sc.walls[i].ay;
            const float d = view.toScreen(px, py).getDistanceFrom(e.position);
            if (d < best) { best = d; res = {px, py}; found = true; }
        }
    }
    if (found) return res;
    if (!e.mods.isAltDown()) { x = std::round(x * 10.0) / 10.0; y = std::round(y * 10.0) / 10.0; }
    return {x, y};
}

// Takes the layer masks from the processor (a click, a loaded project / preset / room) and reacts to a change.
void VerbEditor::syncLayers() {
    const auto now = proc.getLayerModes();
    if (now == layerMode) return;
    const auto before = layerMode;
    layerMode = now;
    for (int i = 0; i < 4; ++i) {
        if (layerMode[(size_t)i] == 0 || before[(size_t)i] == layerMode[(size_t)i]) continue;
        // a selection in a layer that is now locked or hidden is dropped
        const bool wall = selKind == SelKind::Wall && i == LayerWalls;
        bool zone = false;
        if (selKind == SelKind::FloorZone || selKind == SelKind::CeilZone) {
            const auto sc = proc.getDisplayScene();
            const auto& zl = selKind == SelKind::CeilZone ? sc.ceilZones : sc.floorZones;
            if (selWall >= 0 && selWall < (int)zl.size()) zone = zoneLayer(zl[(size_t)selWall], selKind == SelKind::CeilZone) == i;
        }
        if (wall || zone) { selKind = SelKind::Object; selWall = -1; selWalls.clear(); refreshSurface(); }
    }
    updateLayerButtons();
    resized();
    repaint();
}

void VerbEditor::updateLayerButtons() {
    static const char* names[4] = {"Walls", "Floors", "Ceilings", "Plates"};
    for (int i = 0; i < 4; ++i) {
        layerBtn[i].setButtonText(juce::String(names[i]) + (layerMode[i] == 1 ? " (locked)" : layerMode[i] == 2 ? " (hidden)" : ""));
        layerBtn[i].setAlpha(layerMode[i] == 0 ? 1.f : (layerMode[i] == 1 ? 0.75f : 0.5f));
        layerBtn[i].setVisible(inPlan() && tab != 2 && tab != 4 && tab != 5);
    }
    for (auto* b : {&frameAllBtn, &frameSelBtn}) b->setVisible(plane == Plane::Iso && tab != 2 && tab != 4 && tab != 5);  // the 3D view has no layer buttons: its own sit there
}

std::vector<VerbEditor::Pick> VerbEditor::pickCandidates(const verb::Scene& sc, juce::Point<float> pos) {
    std::vector<Pick> out;
    if (layerMode[LayerWalls] == 0) {
        std::vector<std::pair<double, int>> near;
        for (size_t i = 0; i < sc.walls.size(); ++i) {
            if (!canPickSurface(sc, {1, (int)i})) continue;
            const double d = distPointSeg(pos, view.toScreen(sc.walls[i].ax, sc.walls[i].ay), view.toScreen(sc.walls[i].bx, sc.walls[i].by));
            if (d < 7.0) near.push_back({d, (int)i});
        }
        std::sort(near.begin(), near.end());
        for (auto& n : near) out.push_back({SelKind::Wall, n.second});
    }
    double wx, wy;
    view.toWorld(pos, wx, wy);
    const int order[3] = {(int)LayerPlates, zoneLayerCeiling ? (int)LayerCeilings : (int)LayerFloors, zoneLayerCeiling ? (int)LayerFloors : (int)LayerCeilings};
    for (int layer : order) {
        if (layerMode[layer] != 0) continue;
        for (int pass = 0; pass < 2; ++pass) {
            const bool ceiling = pass == 1;
            const auto& zl = ceiling ? sc.ceilZones : sc.floorZones;
            for (int i = (int)zl.size() - 1; i >= 0; --i)
                if (canPickSurface(sc, {ceiling ? 5 : 4, i}) && zoneLayer(zl[(size_t)i], ceiling) == layer && zl[(size_t)i].poly.size() >= 3 && verb::pointInZone(zl[(size_t)i], wx, wy))
                    out.push_back({ceiling ? SelKind::CeilZone : SelKind::FloorZone, i});
        }
    }
    return out;
}

void VerbEditor::mouseDown(const juce::MouseEvent& e) {
    grabKeyboardFocus();
    if (!canvas.contains(e.getPosition())) return;
    if (plane == Plane::Iso) { mouseDown3D(e); return; }
    if (e.mods.isMiddleButtonDown()) {  // middle button: pan the view, whatever is under the pointer
        if (proc.navigationLocked()) return;
        panPending = true;
        panStart = e.position;
        panCx0 = view.minX + view.area.getWidth() / (2 * view.scale);
        panCy0 = view.minY + view.area.getHeight() / (2 * view.scale);
        return;
    }
    if (e.mods.isRightButtonDown()) {  // right click / drag: turn the selected object towards the pointer
        if (selKind == SelKind::Object && inPlan()) {
            rightDragging = true;
            if (auto* pr = proc.apvts.getParameter(verbp::paramId(selected, 3))) pr->beginChangeGesture();
            double x, y;
            view.toWorld(e.position, x, y);
            proc.orientObject(selected, x, y);
            repaint();
        }
        return;
    }
    verb::Scene sc = proc.getDisplayScene();
    dragMode = DragMode::None;
    if (!inPlan()) { mouseDownElevation(e); return; }

    if (tool == Tool::BoxSelect) {  // rubber-band selection of walls
        boxStart = boxEnd = e.position;
        dragMode = DragMode::Box;
        lockView = true;
        return;
    }
    if (tool == Tool::AddFloorZone || tool == Tool::AddCeilZone) {  // click the corners; the first corner closes the zone
        const auto p = snapWorld(e, sc, false);
        if (zonePts.size() >= 3 && view.toScreen(zonePts[0].x, zonePts[0].y).getDistanceFrom(e.position) < 10.f) { finishZone(); return; }
        zonePts.push_back(p);
        repaint();
        return;
    }
    if (tool == Tool::AddWall) {
        if ((int)sc.walls.size() >= kMaxWalls) return;
        addStart = addEnd = snapWorld(e, sc, false);
        dragMode = DragMode::NewWall;
        lockView = true;
        return;
    }

    // channel points of free-placement sources (each one is an independent, draggable point)
    {
        float bd = 11.f;
        int fs = -1, fc = -1;
        for (int s = 0; s < (int)cfgCache.size(); ++s) {
            const verbp::SourceCfg& c = cfgCache[(size_t)s];
            if (!c.freePoints || c.effectiveChannels() <= 1 || c.sum) continue;
            const double az = paramValue(s, 3) * verb::kPi / 180.0, ca = std::cos(az), sa = std::sin(az);
            for (int ch = 0; ch < c.effectiveChannels() && ch < (int)c.ox.size() && ch < (int)c.oy.size(); ++ch) {
                if (ch == c.lfeChannel()) continue;
                const auto p = view.toScreen(paramValue(s, 0) + ca * c.ox[(size_t)ch] - sa * c.oy[(size_t)ch], paramValue(s, 1) + sa * c.ox[(size_t)ch] + ca * c.oy[(size_t)ch]);
                const float d = p.getDistanceFrom(e.position);
                if (d < bd) { bd = d; fs = s; fc = ch; }
            }
        }
        if (fs >= 0) {
            dragMode = DragMode::FreePoint;
            freeSrc = fs;
            freeCh = fc;
            selectObject(fs);
            showTab(0);
            return;
        }
    }

    // sources and listener first
    int best = -1;
    float bestD = 18.f;
    auto test = [&](int obj) {
        const float d = view.toScreen(paramValue(obj, 0), paramValue(obj, 1)).getDistanceFrom(e.position);
        if (d < bestD) { bestD = d; best = obj; }
    };
    for (int s = 0; s < (int)cfgCache.size(); ++s) test(s);
    test(verbp::kListener);
    if (best >= 0) {
        dragMode = DragMode::Object;
        dragging = best;
        dragParamA = 0;
        dragParamB = 1;
        selectObject(best);
        showTab(0);
        for (int k : {dragParamA, dragParamB})
            if (auto* pr = proc.apvts.getParameter(verbp::paramId(best, k))) pr->beginChangeGesture();
        return;
    }

    // Shift+click on a wall: add it to / remove it from the selection (edit several walls at once)
    if (e.mods.isShiftDown() && layerMode[LayerWalls] == 0) {
        int hit = -1;
        double hd = 8.0;
        for (size_t i = 0; i < sc.walls.size(); ++i) {
            if (!canPickSurface(sc, {1, (int)i})) continue;
            const double d = distPointSeg(e.position, view.toScreen(sc.walls[i].ax, sc.walls[i].ay), view.toScreen(sc.walls[i].bx, sc.walls[i].by));
            if (d < hd) { hd = d; hit = (int)i; }
        }
        if (hit >= 0) {
            if (selKind != SelKind::Wall) { selWalls.clear(); }
            auto it = std::find(selWalls.begin(), selWalls.end(), hit);
            if (it == selWalls.end()) selWalls.push_back(hit); else selWalls.erase(it);
            selKind = selWalls.empty() ? SelKind::Object : SelKind::Wall;
            selWall = selWalls.empty() ? -1 : selWalls.back();
            std::vector<verbp::SurfaceRef> refs;
            for (int index : selWalls) refs.push_back({1, index});
            setSurfaceSelection(refs);
            return;
        }
    }

    // corners of the selected zone
    if (selKind == SelKind::FloorZone || selKind == SelKind::CeilZone) {
        const auto& zl = selKind == SelKind::FloorZone ? sc.floorZones : sc.ceilZones;
        if (selWall >= 0 && selWall < (int)zl.size() && canPickSurface(sc, {selKind == SelKind::CeilZone ? 5 : 4, selWall})) {
            const auto& poly = zl[(size_t)selWall].poly;
            for (size_t i = 0; i < poly.size(); ++i)
                if (view.toScreen(poly[i].first, poly[i].second).getDistanceFrom(e.position) < 11.f) {
                    if (beginConstructionDrag({selKind == SelKind::CeilZone ? 5 : 4, selWall}, e)) return;
                    if (e.mods.isAltDown()) setSurfaceSelection({{selKind == SelKind::CeilZone ? 5 : 4, selWall}}, false);
                    pushUndo();
                    dragMode = DragMode::ZoneVertex;
                    zoneVertex = (int)i;
                    lockView = true;
                    return;
                }
        }
    }

    // wall corners
    int bw = -1, bend = 0;
    float bd = 11.f;
    for (size_t i = 0; i < sc.walls.size() && layerMode[LayerWalls] == 0; ++i) {
        if (!canPickSurface(sc, {1, (int)i})) continue;
        for (int end = 0; end < 2; ++end) {
            const float d = view.toScreen(end ? sc.walls[i].bx : sc.walls[i].ax, end ? sc.walls[i].by : sc.walls[i].ay).getDistanceFrom(e.position);
            if (d < bd) { bd = d; bw = (int)i; bend = end; }
        }
    }
    if (bw >= 0) {
        if (beginConstructionDrag({1, bw}, e)) return;
        const double cx = bend ? sc.walls[(size_t)bw].bx : sc.walls[(size_t)bw].ax, cy = bend ? sc.walls[(size_t)bw].by : sc.walls[(size_t)bw].ay;
        dragEnds.clear();
        for (size_t i = 0; i < sc.walls.size(); ++i)
            for (int end = 0; end < 2; ++end)
                if (canPickSurface(sc, {1, (int)i}) && std::hypot((end ? sc.walls[i].bx : sc.walls[i].ax) - cx, (end ? sc.walls[i].by : sc.walls[i].ay) - cy) < 1e-4) dragEnds.push_back({(int)i, end});
        pushUndo();
        dragMode = DragMode::Vertex;
        lockView = true;
        selectSurface(SelKind::Wall, bw, !e.mods.isAltDown());
        return;
    }

    // wall bodies and zones under the pointer. The first press selects the top one; a press on the selected one that
    // does not move (see mouseUp) steps to the next surface that lies under the same point.
    {
        const auto cands = pickCandidates(sc, e.position);
        pickPending = false;
        if (cands.empty()) {  // empty space: dragging pans the view (a plain click does nothing)
            if (proc.navigationLocked()) return;
            panPending = true;
            panStart = e.position;
            panCx0 = view.minX + view.area.getWidth() / (2 * view.scale);
            panCy0 = view.minY + view.area.getHeight() / (2 * view.scale);
            return;
        }
        int cur = 0;
        bool wasSel = false;
        for (size_t i = 0; i < cands.size(); ++i) {
            const bool isSel = cands[i].kind == SelKind::Wall ? (selKind == SelKind::Wall && selWall == cands[i].idx) : (selKind == cands[i].kind && selWall == cands[i].idx);
            if (isSel) { cur = (int)i; wasSel = true; break; }
        }
        pickList = cands;
        pickCur = cur;
        pickWasSelected = wasSel;
        pickDownPos = e.position;
        pickPending = cands.size() > 1;
        const Pick pk = cands[(size_t)cur];
        if (beginConstructionDrag({pk.kind == SelKind::Wall ? 1 : pk.kind == SelKind::CeilZone ? 5 : 4, pk.idx}, e)) return;
        if (pk.kind == SelKind::Wall) {
            pushUndo();
            dragMode = DragMode::Wall;
            lockView = true;
            view.toWorld(e.position, dragStartX, dragStartY);
            const auto& w = sc.walls[(size_t)pk.idx];
            dragOrig = {w.ax, w.ay, w.bx, w.by};
            selectSurface(SelKind::Wall, pk.idx, !e.mods.isAltDown());
        } else {
            const bool ceiling = pk.kind == SelKind::CeilZone;
            const auto& zl = ceiling ? sc.ceilZones : sc.floorZones;
            double wx, wy;
            view.toWorld(e.position, wx, wy);
            zoneLayerCeiling = ceiling;
            if (selKind == pk.kind && selWall == pk.idx) {  // a second press on the selected one moves it
                pushUndo();
                dragMode = DragMode::ZoneMove;
                lockView = true;
                dragStartX = wx;
                dragStartY = wy;
                zoneOrig = zl[(size_t)pk.idx].poly;
            } else {
                selectSurface(pk.kind, pk.idx, !e.mods.isAltDown());
            }
        }
    }
}

// ---------- zones, planes ----------
void VerbEditor::setPlane(Plane p) {
    plane = p;
    viewTop.setToggleState(p == Plane::Top, juce::dontSendNotification);
    viewFront.setToggleState(p == Plane::Front, juce::dontSendNotification);
    viewSide.setToggleState(p == Plane::Side, juce::dontSendNotification);
    viewIso.setToggleState(p == Plane::Iso, juce::dontSendNotification);
    if (p != Plane::Top) {  // drawing tools work on the plan only
        tool = Tool::Move;
        toolMove.setToggleState(true, juce::dontSendNotification);
        zonePts.clear();
    }
    dragMode = DragMode::None;
    lockView = false;
    setAutoView(true);
    updateLayerButtons();
    repaint();
}

void VerbEditor::mouseMove(const juce::MouseEvent& e) {
    hoverPos = e.position;
    if (!zonePts.empty()) repaint();
}

void VerbEditor::finishZone() {
    std::vector<juce::Point<double>> pts;
    for (auto& p : zonePts)  // a double-click adds the last corner twice
        if (pts.empty() || std::hypot(p.x - pts.back().x, p.y - pts.back().y) > 0.02) pts.push_back(p);
    const bool ceiling = tool == Tool::AddCeilZone;
    zonePts.clear();
    if (pts.size() < 3) { repaint(); return; }
    pushUndo();
    int newIndex = -1;
    proc.editScene([&](verb::Scene& s) {
        verb::Material m = verb::surfacePresets()[2];  // Plaster for a ceiling zone
        if (!ceiling)
            for (const auto& pr : verb::surfacePresets())
                if (juce::String(pr.name).containsIgnoreCase("carpet")) { m = pr; break; }  // a floor zone starts as carpet: easy to hear and see
        s.mats.push_back(m);
        verb::Zone z;
        z.mat = (int)s.mats.size() - 1;
        for (auto& p : pts) z.poly.push_back({p.x, p.y});
        auto& list = ceiling ? s.ceilZones : s.floorZones;
        list.push_back(z);
        newIndex = (int)list.size() - 1;
    });
    tool = Tool::Move;
    toolMove.setToggleState(true, juce::dontSendNotification);
    const auto sc = proc.getDisplayScene();
    const auto& list = ceiling ? sc.ceilZones : sc.floorZones;
    if (newIndex >= 0 && newIndex < (int)list.size()) selectSurface(ceiling ? SelKind::CeilZone : SelKind::FloorZone, newIndex);
    repaint();
}

void VerbEditor::mouseDownElevation(const juce::MouseEvent& e) {
    const verb::Scene sc = proc.getDisplayScene();
    const double H = sc.height;
    // sources and listener: drag changes the horizontal position and the height
    int best = -1;
    float bestD = 18.f;
    auto test = [&](int obj) {
        const float d = view.toScreen(horiz(paramValue(obj, 0), paramValue(obj, 1)), paramValue(obj, 2)).getDistanceFrom(e.position);
        if (d < bestD) { bestD = d; best = obj; }
    };
    for (int s = 0; s < (int)cfgCache.size(); ++s) test(s);
    test(verbp::kListener);
    if (best >= 0) {
        dragMode = DragMode::Object;
        dragging = best;
        dragParamA = horizParam();
        dragParamB = 2;
        selectObject(best);
        showTab(0);
        for (int k : {dragParamA, dragParamB})
            if (auto* pr = proc.apvts.getParameter(verbp::paramId(best, k))) pr->beginChangeGesture();
        return;
    }
    // wall rectangles: the top and bottom edges drag the wall's vertical extent, the body selects it
    int hit = -1, edge = 0;
    for (int i = (int)sc.walls.size() - 1; i >= 0 && hit < 0; --i) {
        if (!canPickSurface(sc, {1, i})) continue;
        const auto& w = sc.walls[(size_t)i];
        const double ua = horiz(w.ax, w.ay), ub = horiz(w.bx, w.by);
        const double zb = std::max(0.0, w.z0), zt = std::min(w.z1, H);
        const auto tl = view.toScreen(std::min(ua, ub), zt), br = view.toScreen(std::max(ua, ub), zb);
        juce::Rectangle<float> r(tl, br);
        r = r.withSizeKeepingCentre(std::max(r.getWidth(), 8.f), r.getHeight());
        if (!r.expanded(0.f, 6.f).contains(e.position)) continue;
        hit = i;
        if (std::fabs(e.position.y - r.getY()) < 6.f && zt < H + 1e-6) edge = 1;
        else if (std::fabs(e.position.y - r.getBottom()) < 6.f) edge = 2;
    }
    if (hit >= 0) {
        pushUndo();
        selectSurface(SelKind::Wall, hit, !e.mods.isAltDown());
        if (edge && currentSurfaceSelection().size() < 2) { dragMode = edge == 1 ? DragMode::WallTop : DragMode::WallBottom; lockView = true; }
        return;
    }
    // floor / ceiling lines (and the zones lying on them)
    auto onLine = [&](double z) { return std::fabs(view.toScreen(0, z).y - e.position.y) < 7.f; };
    double u, zz;
    view.toWorld(e.position, u, zz);
    for (int pass = 0; pass < 2; ++pass) {
        const bool ceiling = pass == 0;
        if (!onLine(ceiling ? H : 0.0)) continue;
        const auto& zl = ceiling ? sc.ceilZones : sc.floorZones;
        for (int i = (int)zl.size() - 1; i >= 0; --i) {
            if (!canPickSurface(sc, {ceiling ? 5 : 4, i})) continue;
            double lo = 1e18, hi = -1e18;
            for (auto& p : zl[(size_t)i].poly) { const double v = horiz(p.first, p.second); lo = std::min(lo, v); hi = std::max(hi, v); }
            if (u >= lo && u <= hi) { selectSurface(ceiling ? SelKind::CeilZone : SelKind::FloorZone, i, !e.mods.isAltDown()); return; }
        }
        if (canPickSurface(sc, {ceiling ? 3 : 2, -1})) selectSurface(ceiling ? SelKind::Ceiling : SelKind::Floor, -1);
        return;
    }
    if (proc.navigationLocked()) return;
    panPending = true;
    panStart = e.position;
    panCx0 = view.minX + view.area.getWidth() / (2 * view.scale);
    panCy0 = view.minY + view.area.getHeight() / (2 * view.scale);
}

void VerbEditor::paintElevation(juce::Graphics& g, const verb::Scene& sc, const double* lis) {
    (void)lis;
    const double H = sc.height;
    const auto classColour = [&](int mat) {
        return mat >= 0 && mat < (int)sc.mats.size() ? juce::Colour(verb::surfaceClasses()[(size_t)std::min(std::max(sc.mats[(size_t)mat].cls, 0), (int)verb::SC_Custom)].argb) : kWall;
    };
    const float x0 = view.area.getX(), x1 = view.area.getRight();
    // floor and ceiling
    const float yf = view.toScreen(0, 0).y, yc = view.toScreen(0, H).y;
    g.setColour(classColour(sc.floorMat).withAlpha(0.9f));
    if (!sc.floorEditor.hidden && layerMode[LayerFloors] != 2) g.drawLine(x0, yf, x1, yf, selKind == SelKind::Floor ? 2.4f : 1.4f);
    if (sc.ceilEditor.hidden || layerMode[LayerCeilings] == 2) {
        // Hidden editor surfaces remain in the acoustic scene.
    } else if (sc.ceilMat >= 0) {
        g.setColour(classColour(sc.ceilMat).withAlpha(0.9f));
        g.drawLine(x0, yc, x1, yc, selKind == SelKind::Ceiling ? 2.4f : 1.4f);
    } else {
        const float dash[2] = {4.f, 8.f};
        g.setColour(juce::Colours::grey);
        g.drawDashedLine(juce::Line<float>(x0, yc, x1, yc), dash, 2, 1.f);
    }
    if (selKind == SelKind::Floor && !sc.floorEditor.hidden && layerMode[LayerFloors] != 2) { g.setColour(kSel); g.drawLine(x0, yf, x1, yf, 2.4f); }
    if (selKind == SelKind::Ceiling && !sc.ceilEditor.hidden && layerMode[LayerCeilings] != 2) { g.setColour(kSel); g.drawLine(x0, yc, x1, yc, 2.4f); }
    // zones: a bar along the line over the zone's extent
    for (int pass = 0; pass < 2; ++pass) {
        const bool ceiling = pass == 1;
        const auto& zl = ceiling ? sc.ceilZones : sc.floorZones;
        for (size_t i = 0; i < zl.size(); ++i) {
            if (zl[i].editor.hidden || layerMode[zoneLayer(zl[i], ceiling)] == 2) continue;
            double lo = 1e18, hi = -1e18;
            for (auto& p : zl[i].poly) { const double v = horiz(p.first, p.second); lo = std::min(lo, v); hi = std::max(hi, v); }
            const float sx0 = view.toScreen(lo, 0).x, sx1 = view.toScreen(hi, 0).x, y = zl[i].z >= 0 ? view.toScreen(0, zl[i].z).y : (ceiling ? yc + 6.f : yf - 6.f);  // a plate sits at its own height
            const bool sel = isSurfaceSelected({ceiling ? 5 : 4, (int)i});
            if (zl[i].mat < 0) {  // opening
                g.setColour(sel ? kSel : juce::Colours::black);
                g.fillRect(sx0, yc - 3.f, sx1 - sx0, 6.f);
                g.setColour(juce::Colours::grey);
                g.drawRect(sx0, yc - 3.f, sx1 - sx0, 6.f, 1.f);
            } else {
                g.setColour(sel ? kSel : classColour(zl[i].mat));
                g.fillRect(sx0, y - 2.5f, sx1 - sx0, 5.f);
            }
        }
    }
    // walls as rectangles over their horizontal extent and height range
    for (size_t i = 0; i < sc.walls.size(); ++i) {
        const auto& w = sc.walls[i];
        if (w.editor.hidden || layerMode[LayerWalls] == 2) continue;
        const double ua = horiz(w.ax, w.ay), ub = horiz(w.bx, w.by);
        const double zb = std::max(0.0, w.z0), zt = std::min(w.z1, H);
        const auto tl = view.toScreen(std::min(ua, ub), zt), br = view.toScreen(std::max(ua, ub), zb);
        juce::Rectangle<float> r(tl, br);
        r = r.withSizeKeepingCentre(std::max(r.getWidth(), 4.f), r.getHeight());
        const bool sel = wallSelected((int)i);
        const double t = w.mat >= 0 && w.mat < (int)sc.mats.size() ? meanOf(sc.mats[(size_t)w.mat].tau) : 0.0;
        const juce::Colour c = sel ? kSel : classColour(w.mat);
        g.setColour(c.withAlpha(t > 0.02 ? 0.035f : (sel ? 0.12f : 0.07f)));  // a light veil: the outline carries the shape
        g.fillRect(r);
        g.setColour(c.withAlpha(sel ? 1.f : 0.55f));
        g.drawRect(r, sel ? 1.8f : 1.f);
        if (sel) {
            g.setFont(12.f);
            g.drawText(juce::String(zb, 2) + " - " + juce::String(zt, 2) + " m", (int)r.getX() - 30, (int)r.getY() - 16, (int)r.getWidth() + 60, 14, juce::Justification::centred);
        }
    }
    // sources and listener at their heights
    auto drawObj = [&](int obj, juce::Colour c, const juce::String& label) {
        const auto p = view.toScreen(horiz(paramValue(obj, 0), paramValue(obj, 1)), paramValue(obj, 2));
        const bool sel = selKind == SelKind::Object && obj == selected;
        const float r = sel ? 6.f : 5.f;
        g.setColour(c.withAlpha(sel ? 0.22f : 0.14f));
        g.fillEllipse(p.x - r * 2.2f, p.y - r * 2.2f, r * 4.4f, r * 4.4f);
        g.setColour(c);
        g.fillEllipse(p.x - r, p.y - r, 2 * r, 2 * r);
        if (sel) { g.setColour(c.withAlpha(0.9f)); g.drawEllipse(p.x - r - 3, p.y - r - 3, 2 * r + 6, 2 * r + 6, 1.f); }
        g.setColour(c.withAlpha(0.35f));
        g.drawLine(p.x, p.y + r, p.x, yf, 1.f);  // drop line to the floor
        g.setColour(sel ? skin::text : skin::textMid);
        g.setFont(juce::Font(juce::FontOptions(12.f)));
        g.drawText(label + "  " + juce::String(paramValue(obj, 2), 2) + " m", (int)p.x - 70, (int)p.y + 11, 140, 15, juce::Justification::centred);
    };
    for (int s = 0; s < (int)cfgCache.size(); ++s) drawObj(s, srcColour(s), juce::String(cfgCache[(size_t)s].name));
    drawObj(verbp::kListener, kLis, "Listener");
    g.setColour(juce::Colours::grey);
    g.setFont(12.f);
    g.drawText(plane == Plane::Front ? "FRONT view: x across, height up" : "SIDE view: y across, height up", (int)x0 + 6, (int)view.area.getY() + 2, 260, 14, juce::Justification::left);
}

// A light 3D view: perspective orbit camera, walls as veils with their height range, zones on the floor and ceiling,
// sources and listener with drop lines. Read-only; the editing happens in the plan and the elevations.
// Scene extents (walls, zones, sources, listener) -> the camera's scene centre / radius and its viewport.
VerbEditor::Bounds3D VerbEditor::setup3D(const verb::Scene& sc) {
    Bounds3D b;
    b.H = sc.height;
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    auto grow = [&](double x, double y) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); };
    for (auto& w : sc.walls) { grow(w.ax, w.ay); grow(w.bx, w.by); }
    for (auto* zl : {&sc.floorZones, &sc.ceilZones})
        for (auto& z : *zl) for (auto& p : z.poly) grow(p.first, p.second);
    for (int s = 0; s < (int)cfgCache.size(); ++s) grow(paramValue(s, 0), paramValue(s, 1));
    grow(paramValue(verbp::kListener, 0), paramValue(verbp::kListener, 1));
    if (x1 < x0) { x0 = y0 = -5; x1 = y1 = 5; }
    b.x0 = x0; b.y0 = y0; b.x1 = x1; b.y1 = y1;
    bounds3D = b;
    const double radius = 0.5 * std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0) + b.H * b.H) + 0.5;
    const auto sceneName = proc.getSceneName();
    if (sceneName != camSceneName) { camSceneName = sceneName; cam.followScene = true; cam.zoom = 1.0; }  // a new room: look at it as a whole
    cam.setScene({0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * b.H}, radius);
    const auto area = canvas.reduced(10).toFloat();
    cam.setViewport(area.getCentreX(), area.getCentreY(), area.getWidth(), area.getHeight());
    return b;
}

std::vector<verbp::Cam3D::Vec> VerbEditor::sceneCorners3D() const {
    const auto& b = bounds3D;
    std::vector<verbp::Cam3D::Vec> c;
    for (double x : {b.x0, b.x1}) for (double y : {b.y0, b.y1}) for (double z : {0.0, b.H}) c.push_back({x, y, z});
    return c;
}

void VerbEditor::frameAll3D() { cam.frameAll(sceneCorners3D()); }

// Fits the selected object (a cube of 3 m around it) or the selected surfaces; nothing selected: the whole scene.
void VerbEditor::frameSelection3D() {
    const auto sc = proc.getDisplayScene();
    std::vector<verbp::Cam3D::Vec> pts;
    if (selKind == SelKind::Object) {
        const double x = paramValue(selected, 0), y = paramValue(selected, 1), z = paramValue(selected, 2), h = 1.5;
        for (double dx : {-h, h}) for (double dy : {-h, h}) for (double dz : {-h, h}) pts.push_back({x + dx, y + dy, z + dz});
    } else {
        const auto& b = bounds3D;
        for (auto ref : currentSurfaceSelection()) {
            if (ref.kind == 1 && ref.index >= 0 && ref.index < (int)sc.walls.size()) {
                const auto& w = sc.walls[(size_t)ref.index];
                const double zb = std::max(0.0, w.z0), zt = std::min(w.z1, sc.height);
                for (double z : {zb, zt}) { pts.push_back({w.ax, w.ay, z}); pts.push_back({w.bx, w.by, z}); }
            } else if (ref.kind == 2 || ref.kind == 3) {
                const double z = ref.kind == 2 ? 0.0 : sc.height;
                for (double x : {b.x0, b.x1}) for (double y : {b.y0, b.y1}) pts.push_back({x, y, z});
            } else if (ref.kind == 4 || ref.kind == 5) {
                const auto& zl = ref.kind == 5 ? sc.ceilZones : sc.floorZones;
                if (ref.index < 0 || ref.index >= (int)zl.size()) continue;
                const double z = zl[(size_t)ref.index].z >= 0 ? zl[(size_t)ref.index].z : (ref.kind == 5 ? sc.height : 0.0);
                for (auto& p : zl[(size_t)ref.index].poly) pts.push_back({p.first, p.second, z});
            }
        }
    }
    if (pts.empty()) { frameAll3D(); return; }
    cam.frame(pts);
}

// What is under the pointer in the 3D view: a source / the listener (nearest within 12 px), else the nearest wall or zone
// polygon. `point` is its centre in world coordinates (the new orbit centre).
VerbEditor::Pick3D VerbEditor::pick3D(const verb::Scene& sc, juce::Point<float> pos) {
    Pick3D r;
    auto screen = [&](double x, double y, double z) { const auto q = cam.project({x, y, z}); return juce::Point<float>((float)q.x, (float)q.y); };
    double best = 12.0;
    for (int obj = 0; obj <= (int)cfgCache.size(); ++obj) {
        const int o = obj == (int)cfgCache.size() ? verbp::kListener : obj;
        const double x = paramValue(o, 0), y = paramValue(o, 1), z = paramValue(o, 2);
        const double d = screen(x, y, z).getDistanceFrom(pos);
        if (d < best) { best = d; r.hit = true; r.point = {x, y, z}; }
    }
    if (r.hit) return r;
    auto inside = [&](const std::vector<juce::Point<float>>& poly) {  // even-odd rule on the screen
        bool in = false;
        for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
            if ((poly[i].y > pos.y) != (poly[j].y > pos.y) && pos.x < (poly[j].x - poly[i].x) * (pos.y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x) in = !in;
        return in;
    };
    double nearest = 1e18;
    auto consider = [&](const std::vector<verbp::Cam3D::Vec>& pts, verbp::Cam3D::Vec centre) {
        std::vector<juce::Point<float>> poly;
        for (auto& p : pts) poly.push_back(screen(p.x, p.y, p.z));
        if (poly.size() < 3 || !inside(poly)) return;
        const double depth = cam.project(centre).depth;
        if (depth < nearest) { nearest = depth; r.hit = true; r.point = centre; }
    };
    const double H = sc.height;
    if (layerMode[LayerWalls] != 2)
        for (auto& w : sc.walls) {
            if (w.editor.hidden) continue;
            const double zb = std::max(0.0, w.z0), zt = std::min(w.z1, H);
            consider({{w.ax, w.ay, zb}, {w.bx, w.by, zb}, {w.bx, w.by, zt}, {w.ax, w.ay, zt}}, {0.5 * (w.ax + w.bx), 0.5 * (w.ay + w.by), 0.5 * (zb + zt)});
        }
    for (int c = 0; c < 2; ++c)
        for (auto& z : c ? sc.ceilZones : sc.floorZones) {
            if (z.poly.size() < 3 || z.editor.hidden || layerMode[zoneLayer(z, c == 1)] == 2) continue;
            const double zz = z.z >= 0 ? z.z : (c ? H : 0.0);
            std::vector<verbp::Cam3D::Vec> pts;
            verbp::Cam3D::Vec mid{0, 0, zz};
            for (auto& p : z.poly) { pts.push_back({p.first, p.second, zz}); mid.x += p.first / (double)z.poly.size(); mid.y += p.second / (double)z.poly.size(); }
            consider(pts, mid);
        }
    return r;
}

void VerbEditor::mouseDown3D(const juce::MouseEvent& e) {
    if (e.mods.isRightButtonDown()) return;  // turning a source / the listener towards the pointer is a plan gesture
    const auto sc = proc.getDisplayScene();
    setup3D(sc);
    if (e.mods.isMiddleButtonDown() || (e.mods.isLeftButtonDown() && e.mods.isShiftDown())) {  // pan; respects Lock pan, orbit and zoom stay free
        if (proc.navigationLocked()) return;
        panning3D = true;
        pan3DLast = e.position;
        const auto hit = pick3D(sc, e.position);
        pan3DDepth = hit.hit ? cam.project(hit.point).depth : 0.0;  // what was grabbed follows the pointer exactly
        return;
    }
    orbiting = true;
    orbitStart = e.position;
    orbitYaw0 = cam.yaw;
    orbitPitch0 = cam.pitch;
}

void VerbEditor::paint3D(juce::Graphics& g, const verb::Scene& sc, const double* lis) {
    (void)lis;
    const double H = sc.height;
    const Bounds3D bb = setup3D(sc);
    const double x0 = bb.x0, y0 = bb.y0, x1 = bb.x1, y1 = bb.y1;
    const auto area = canvas.reduced(10).toFloat();
    struct P2 { float x, y; double depth; };
    auto proj = [&](double x, double y, double z) {
        const auto q = cam.project({x, y, z});
        return P2{(float)q.x, (float)q.y, q.depth};
    };
    const auto classColour = [&](int mat) {
        return mat >= 0 && mat < (int)sc.mats.size() ? juce::Colour(verb::surfaceClasses()[(size_t)std::min(std::max(sc.mats[(size_t)mat].cls, 0), (int)verb::SC_Custom)].argb) : skin::textMid;
    };
    for(int o=0;o<=verbp::kMaxSources;++o){auto p=proc.getMovementPath(o);if(p.points.size()<2)continue;verbp::CompiledPath t;t.build(p);g.setColour(o==verbp::kListener?kLis:srcColour(o));
        for(size_t i=1;i<t.points.size();++i){auto a=proj(t.points[i-1][0],t.points[i-1][1],t.points[i-1][2]),b=proj(t.points[i][0],t.points[i][1],t.points[i][2]);g.drawLine(a.x,a.y,b.x,b.y,1.4f);}
        auto q=t.evaluate(proc.apvts.getRawParameterValue(VerbProcessor::pathParamId(o))->load());auto v=proj(q[0],q[1],q[2]);g.drawEllipse(v.x-5,v.y-5,10,10,2.f);}
    // floor: a faint slab with a 1 m grid, then the zones
    {
        const double gx0 = std::floor(x0) - 1, gx1 = std::ceil(x1) + 1, gy0 = std::floor(y0) - 1, gy1 = std::ceil(y1) + 1;
        juce::Path floorP;
        const auto a = proj(gx0, gy0, 0), b = proj(gx1, gy0, 0), c = proj(gx1, gy1, 0), d = proj(gx0, gy1, 0);
        floorP.startNewSubPath(a.x, a.y);
        floorP.lineTo(b.x, b.y);
        floorP.lineTo(c.x, c.y);
        floorP.lineTo(d.x, d.y);
        floorP.closeSubPath();
        g.setColour(classColour(sc.floorMat).withAlpha(0.05f));
        if (!sc.floorEditor.hidden && layerMode[LayerFloors] != 2) g.fillPath(floorP);
        g.setColour(skin::gridLine);
        const double step = (gx1 - gx0 > 60 || gy1 - gy0 > 60) ? 5.0 : 1.0;
        for (double x = gx0; x <= gx1 + 1e-6; x += step) { const auto p = proj(x, gy0, 0), q = proj(x, gy1, 0); g.drawLine(p.x, p.y, q.x, q.y, 0.8f); }
        for (double y = gy0; y <= gy1 + 1e-6; y += step) { const auto p = proj(gx0, y, 0), q = proj(gx1, y, 0); g.drawLine(p.x, p.y, q.x, q.y, 0.8f); }
    }
    auto drawZones = [&](const std::vector<verb::Zone>& zl, double z, bool ceiling) {
        for (size_t i = 0; i < zl.size(); ++i) {
            if (zl[i].poly.size() < 3 || zl[i].editor.hidden || layerMode[zoneLayer(zl[i], ceiling)] == 2) continue;
            juce::Path p;
            for (size_t k = 0; k < zl[i].poly.size(); ++k) {
                const auto q = proj(zl[i].poly[k].first, zl[i].poly[k].second, zl[i].z >= 0 ? zl[i].z : z);  // a plate has its own height
                if (k == 0) p.startNewSubPath(q.x, q.y); else p.lineTo(q.x, q.y);
            }
            p.closeSubPath();
            const bool sel = isSurfaceSelected({ceiling ? 5 : 4, (int)i});
            const juce::Colour c = zl[i].mat < 0 ? skin::textDim : classColour(zl[i].mat);
            g.setColour(c.withAlpha(ceiling ? 0.06f : 0.16f));
            g.fillPath(p);
            g.setColour(sel ? kSel : c.withAlpha(0.8f));
            if (ceiling) {
                const float dash[2] = {5.f, 4.f};
                juce::Path dp;
                juce::PathStrokeType(1.f).createDashedStroke(dp, p, dash, 2);
                g.fillPath(dp);
            } else {
                g.strokePath(p, juce::PathStrokeType(sel ? 1.8f : 1.f));
            }
        }
    };
    drawZones(sc.floorZones, 0.0, false);
    // walls back to front
    struct WallQ { int i; double depth; };
    std::vector<WallQ> order;
    for (int i = 0; i < (int)sc.walls.size(); ++i) {
        const auto& w = sc.walls[(size_t)i];
        if (w.editor.hidden || layerMode[LayerWalls] == 2) continue;
        order.push_back({i, proj(0.5 * (w.ax + w.bx), 0.5 * (w.ay + w.by), 0.5 * H).depth});
    }
    std::sort(order.begin(), order.end(), [](const WallQ& a, const WallQ& b) { return a.depth > b.depth; });
    for (auto& o : order) {
        const auto& w = sc.walls[(size_t)o.i];
        const double zb = std::max(0.0, w.z0), zt = std::min(w.z1, H);
        const auto a = proj(w.ax, w.ay, zb), b = proj(w.bx, w.by, zb), c = proj(w.bx, w.by, zt), d = proj(w.ax, w.ay, zt);
        juce::Path q;
        q.startNewSubPath(a.x, a.y);
        q.lineTo(b.x, b.y);
        q.lineTo(c.x, c.y);
        q.lineTo(d.x, d.y);
        q.closeSubPath();
        const bool sel = wallSelected(o.i);
        const double t = w.mat >= 0 && w.mat < (int)sc.mats.size() ? meanOf(sc.mats[(size_t)w.mat].tau) : 0.0;
        const juce::Colour col = sel ? kSel : classColour(w.mat);
        g.setColour(col.withAlpha(t > 0.02 ? 0.04f : (sel ? 0.20f : 0.09f)));
        g.fillPath(q);
        g.setColour(col.withAlpha(sel ? 1.f : 0.6f));
        g.strokePath(q, juce::PathStrokeType(sel ? 1.8f : 1.f));
    }
    if (sc.ceilMat >= 0 || !sc.ceilZones.empty()) {  // the ceiling outline and its zones
        if (sc.ceilMat >= 0) {
            const auto a = proj(x0, y0, H), b = proj(x1, y0, H), c = proj(x1, y1, H), d = proj(x0, y1, H);
            juce::Path p;
            p.startNewSubPath(a.x, a.y);
            p.lineTo(b.x, b.y);
            p.lineTo(c.x, c.y);
            p.lineTo(d.x, d.y);
            p.closeSubPath();
            const float dash[2] = {3.f, 5.f};
            juce::Path dp;
            juce::PathStrokeType(1.f).createDashedStroke(dp, p, dash, 2);
            g.setColour(skin::violet.withAlpha(0.5f));
            g.fillPath(dp);
        }
        drawZones(sc.ceilZones, H, true);
    }
    // sources and listener
    auto drawObj = [&](int obj, juce::Colour c, const juce::String& label) {
        const double x = paramValue(obj, 0), y = paramValue(obj, 1), z = paramValue(obj, 2);
        const auto p = proj(x, y, z), f = proj(x, y, 0);
        const bool sel = selKind == SelKind::Object && obj == selected;
        g.setColour(c.withAlpha(0.35f));
        g.drawLine(p.x, p.y, f.x, f.y, 1.f);
        g.fillEllipse(f.x - 2.5f, f.y - 1.5f, 5.f, 3.f);
        const float r = sel ? 6.f : 5.f;
        g.setColour(c.withAlpha(0.2f));
        g.fillEllipse(p.x - r * 2.2f, p.y - r * 2.2f, r * 4.4f, r * 4.4f);
        g.setColour(c);
        g.fillEllipse(p.x - r, p.y - r, 2 * r, 2 * r);
        g.setColour(sel ? skin::text : skin::textMid);
        g.setFont(juce::Font(juce::FontOptions(12.f)));
        g.drawText(label, (int)p.x - 50, (int)p.y + 9, 100, 15, juce::Justification::centred);
    };
    for (int s = 0; s < (int)cfgCache.size(); ++s) drawObj(s, srcColour(s), juce::String(cfgCache[(size_t)s].name));
    drawObj(verbp::kListener, kLis, "Listener");
}

void VerbEditor::setAutoView(bool on) {
    autoFit = on;
    autoViewBtn.setToggleState(on, juce::dontSendNotification);
    repaint();
}

void VerbEditor::zoomView(double factor) {
    if (autoFit) setAutoView(false);
    vScale = std::min(400.0, std::max(0.5, vScale * factor));
    repaint();
}

void VerbEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (!canvas.contains(e.getPosition())) return;
    if (plane == Plane::Iso) {  // zoom towards the pointer: the point under it stays under it
        setup3D(proc.getDisplayScene());
        cam.zoomAt(std::pow(1.2, wheel.deltaY * 10.0), e.position.x, e.position.y);
        repaint();
        return;
    }
    if (autoFit) setAutoView(false);  // the wheel takes over the view; vCx/vCy/vScale hold the fitted one
    const double wx = vCx + (e.position.x - view.area.getCentreX()) / vScale;  // the point under the pointer stays put
    const double wy = vCy - (e.position.y - view.area.getCentreY()) / vScale;
    vScale = std::min(400.0, std::max(0.5, vScale * std::pow(1.25, wheel.deltaY * 10.0)));
    vCx = wx - (e.position.x - view.area.getCentreX()) / vScale;
    vCy = wy + (e.position.y - view.area.getCentreY()) / vScale;
    repaint();
}

void VerbEditor::mouseDoubleClick(const juce::MouseEvent& e) {
    if (plane == Plane::Iso) {  // on an object: orbit around it from now on; on empty space: fit the whole scene
        if (!canvas.contains(e.getPosition())) return;
        const auto sc = proc.getDisplayScene();
        setup3D(sc);
        const auto hit = pick3D(sc, e.position);
        if (hit.hit) cam.centreOn(hit.point); else frameAll3D();
        repaint();
        return;
    }
    if (!zonePts.empty()) { finishZone(); return; }  // double-click closes the zone being drawn
    if (canvas.contains(e.getPosition()) && !e.mods.isAnyModifierKeyDown()) setAutoView(true);  // back to following the objects
}

void VerbEditor::mouseDrag(const juce::MouseEvent& e) {
    if (panning3D) {
        if (proc.navigationLocked()) { panning3D = false; return; }
        setup3D(proc.getDisplayScene());
        const auto d = e.position - pan3DLast;
        pan3DLast = e.position;
        cam.pan(d.x, d.y, pan3DDepth);
        repaint();
        return;
    }
    if (orbiting) {
        cam.yaw = orbitYaw0 - (e.position.x - orbitStart.x) * 0.008;
        cam.pitch = std::min(1.5, std::max(-0.2, orbitPitch0 + (e.position.y - orbitStart.y) * 0.008));
        repaint();
        return;
    }
    if (dragMode == DragMode::Box) {
        boxEnd = e.position;
        repaint();
        return;
    }
    if (panPending) {
        if (proc.navigationLocked()) { panPending = panning = false; return; }
        const auto d = e.position - panStart;
        if (!panning && std::hypot(d.x, d.y) < 3.f) return;
        if (!panning) { panning = true; setAutoView(false); }
        vCx = panCx0 - d.x / vScale;
        vCy = panCy0 + d.y / vScale;
        repaint();
        return;
    }
    if (rightDragging) {
        double x, y;
        view.toWorld(e.position, x, y);
        proc.orientObject(selected, x, y);
        repaint();
        return;
    }
    if (dragMode == DragMode::FreePoint && freeSrc >= 0 && freeSrc < (int)cfgCache.size()) {
        double x, y;
        view.toWorld(e.position, x, y);
        const double az = paramValue(freeSrc, 3) * verb::kPi / 180.0, ca = std::cos(az), sa = std::sin(az);
        const double dx = x - paramValue(freeSrc, 0), dy = y - paramValue(freeSrc, 1);
        verbp::SourceCfg& c = cfgCache[(size_t)freeSrc];
        const float oz = freeCh < (int)c.oz.size() ? c.oz[(size_t)freeCh] : 0.f;
        const float ox = (float)(dx * ca + dy * sa), oy = (float)(-dx * sa + dy * ca);
        proc.setPointOffset(freeSrc, freeCh, ox, oy, oz);
        if (freeCh < (int)c.ox.size() && freeCh < (int)c.oy.size()) { c.ox[(size_t)freeCh] = ox; c.oy[(size_t)freeCh] = oy; }
        repaint();
        return;
    }
    if (dragMode == DragMode::Construction) {
        double x, y; view.toWorld(e.position, x, y);
        double dx = x - dragStartX, dy = y - dragStartY;
        if (!e.mods.isAltDown()) { dx = std::round(dx * 10) / 10; dy = std::round(dy * 10) / 10; }
        const auto original = constructionOriginal; const auto refs = constructionSelection;
        proc.editScene([original, refs, dx, dy](verb::Scene& s) { verbp::translateSurfaces(s, original, refs, dx, dy); });
        repaint();
    } else if (dragMode == DragMode::Object && dragging >= 0) {
        double x, y;
        view.toWorld(e.position, x, y);  // free placement: inside, outside or beside the walls
        if (inPlan()) {
            setParam(verbp::paramId(dragging, 0), x);
            setParam(verbp::paramId(dragging, 1), y);
        } else {  // elevation: (x or y, height)
            setParam(verbp::paramId(dragging, dragParamA), x);
            setParam(verbp::paramId(dragging, 2), std::max(0.0, y));
        }
        repaint();
    } else if (dragMode == DragMode::WallTop || dragMode == DragMode::WallBottom) {
        double u, z;
        view.toWorld(e.position, u, z);
        z = std::round(z * 20.0) / 20.0;
        const int wi = selWall;
        const bool top = dragMode == DragMode::WallTop;
        proc.editScene([wi, z, top](verb::Scene& s) {
            if (wi < 0 || wi >= (int)s.walls.size()) return;
            auto& w = s.walls[(size_t)wi];
            const double zt = std::min(w.z1, s.height);
            if (top) w.z1 = z >= s.height - 0.025 ? 1e9 : std::max(w.z0 + 0.05, z);  // the ceiling = full height
            else w.z0 = std::min(std::max(0.0, z), zt - 0.05);
        });
        refreshSurface();
        repaint();
    } else if (dragMode == DragMode::ZoneVertex || dragMode == DragMode::ZoneMove) {
        verb::Scene sc = proc.getDisplayScene();
        const bool ceiling = selKind == SelKind::CeilZone;
        const int zi = selWall;
        if (dragMode == DragMode::ZoneVertex) {
            const auto p = snapWorld(e, sc, false);
            const int vi = zoneVertex;
            proc.editScene([p, vi, ceiling, zi](verb::Scene& s) {
                auto& zl = ceiling ? s.ceilZones : s.floorZones;
                if (zi < 0 || zi >= (int)zl.size() || vi < 0 || vi >= (int)zl[(size_t)zi].poly.size()) return;
                zl[(size_t)zi].poly[(size_t)vi] = {p.x, p.y};
            });
        } else {
            double x, y;
            view.toWorld(e.position, x, y);
            double dx = x - dragStartX, dy = y - dragStartY;
            if (!e.mods.isAltDown()) { dx = std::round(dx * 10.0) / 10.0; dy = std::round(dy * 10.0) / 10.0; }
            const auto orig = zoneOrig;
            proc.editScene([dx, dy, ceiling, zi, orig](verb::Scene& s) {
                auto& zl = ceiling ? s.ceilZones : s.floorZones;
                if (zi < 0 || zi >= (int)zl.size() || zl[(size_t)zi].poly.size() != orig.size()) return;
                for (size_t k = 0; k < orig.size(); ++k) zl[(size_t)zi].poly[k] = {orig[k].first + dx, orig[k].second + dy};
            });
        }
        repaint();
    } else if (dragMode == DragMode::NewWall) {
        verb::Scene sc = proc.getDisplayScene();
        addEnd = snapWorld(e, sc, false);
        repaint();
    } else if (dragMode == DragMode::Vertex) {
        verb::Scene sc = proc.getDisplayScene();
        const auto p = snapWorld(e, sc, true);
        const auto ends = dragEnds;
        proc.editScene([p, ends](verb::Scene& s) {
            for (auto& pr : ends) {
                if (pr.first < 0 || pr.first >= (int)s.walls.size()) continue;
                auto& w = s.walls[(size_t)pr.first];
                (pr.second ? w.bx : w.ax) = p.x;
                (pr.second ? w.by : w.ay) = p.y;
            }
        });
        repaint();
    } else if (dragMode == DragMode::Wall && selWall >= 0) {
        double x, y;
        view.toWorld(e.position, x, y);
        double dx = x - dragStartX, dy = y - dragStartY;
        if (!e.mods.isAltDown()) { dx = std::round(dx * 10.0) / 10.0; dy = std::round(dy * 10.0) / 10.0; }
        const int wi = selWall;
        const auto o = dragOrig;
        proc.editScene([wi, dx, dy, o](verb::Scene& s) {
            if (wi < 0 || wi >= (int)s.walls.size()) return;
            auto& w = s.walls[(size_t)wi];
            w.ax = o[0] + dx; w.ay = o[1] + dy; w.bx = o[2] + dx; w.by = o[3] + dy;
        });
        repaint();
    }
}

void VerbEditor::mouseUp(const juce::MouseEvent& e) {
    if (orbiting || panning3D) { orbiting = panning3D = false; return; }
    if (dragMode == DragMode::Box) {  // select every wall the rectangle touches
        const auto rect = juce::Rectangle<float>(boxStart, boxEnd);
        const verb::Scene sc = proc.getDisplayScene();
        if (!e.mods.isShiftDown() || selKind != SelKind::Wall) selWalls.clear();
        auto touches = [&](const verb::Wall& w) {
            const auto p0 = view.toScreen(w.ax, w.ay), p1 = view.toScreen(w.bx, w.by);
            if (rect.contains(p0) || rect.contains(p1)) return true;
            const juce::Line<float> seg(p0, p1);
            juce::Point<float> tmp;
            return seg.intersects(juce::Line<float>(rect.getTopLeft(), rect.getTopRight()), tmp) || seg.intersects(juce::Line<float>(rect.getTopRight(), rect.getBottomRight()), tmp) ||
                   seg.intersects(juce::Line<float>(rect.getBottomRight(), rect.getBottomLeft()), tmp) || seg.intersects(juce::Line<float>(rect.getBottomLeft(), rect.getTopLeft()), tmp);
        };
        for (int i = 0; i < (int)sc.walls.size(); ++i)
            if (canPickSurface(sc, {1, i}) && touches(sc.walls[(size_t)i]) && std::find(selWalls.begin(), selWalls.end(), i) == selWalls.end()) selWalls.push_back(i);
        dragMode = DragMode::None;
        lockView = false;
        if (!selWalls.empty()) {
            selKind = SelKind::Wall;
            selWall = selWalls.back();
            showTab(1);
        } else {
            selKind = SelKind::Object;
            selWall = -1;
        }
        std::vector<verbp::SurfaceRef> refs; for (int index : selWalls) refs.push_back({1, index});
        setSurfaceSelection(refs);
        refreshSurface();
        resized();
        repaint();
        return;
    }
    if (panPending) {
        panPending = panning = false;
        return;
    }
    if (rightDragging) {
        if (auto* pr = proc.apvts.getParameter(verbp::paramId(selected, 3))) pr->endChangeGesture();
        rightDragging = false;
        return;
    }
    if (pickPending && pickWasSelected && pickList.size() > 1 && e.position.getDistanceFrom(pickDownPos) < 4.f) {
        // a click on the selected surface that did not move: pick the next one under the same point
        pickCur = (pickCur + 1) % (int)pickList.size();
        const Pick pk = pickList[(size_t)pickCur];
        pickPending = false;
        dragMode = DragMode::None;
        lockView = false;
        if (pk.kind != SelKind::Wall) zoneLayerCeiling = pk.kind == SelKind::CeilZone;
        selectSurface(pk.kind, pk.idx, !e.mods.isAltDown());
        return;
    }
    pickPending = false;
    if (dragMode == DragMode::FreePoint) {
        freeSrc = freeCh = -1;
        refreshSources();
    } else if (dragMode == DragMode::Object && dragging >= 0) {
        for (int k : {dragParamA, dragParamB})
            if (auto* pr = proc.apvts.getParameter(verbp::paramId(dragging, k))) pr->endChangeGesture();
        dragging = -1;
    } else if (dragMode == DragMode::NewWall) {
        if (std::hypot(addEnd.x - addStart.x, addEnd.y - addStart.y) > 0.1) {
            pushUndo();
            const auto a = addStart, b2 = addEnd;
            const SelKind kind = selKind;
            const int sw = selWall;
            int newIndex = -1;
            proc.editScene([&](verb::Scene& s) {
                verb::Material m = verb::surfacePresets()[2];  // Plaster unless a wall is selected: then copy its surface
                if (kind == SelKind::Wall && sw >= 0 && sw < (int)s.walls.size()) m = s.mats[(size_t)s.walls[(size_t)sw].mat];
                s.mats.push_back(m);
                s.walls.push_back(verb::Wall{a.x, a.y, b2.x, b2.y, (int)s.mats.size() - 1});
                newIndex = (int)s.walls.size() - 1;
            });
            if (newIndex >= 0 && newIndex < (int)proc.getDisplayScene().walls.size()) selectSurface(SelKind::Wall, newIndex);
        }
    }
    dragMode = DragMode::None;
    lockView = false;
    zoneVertex = -1;
    dragEnds.clear();
    constructionSelection.clear();
    repaint();
}

void VerbEditor::refreshCreativeControls() {
    const bool creative = proc.apvts.getRawParameterValue("mode")->load() >= .5f;
    for (auto* c : std::initializer_list<juce::Component*>{&earlySlider,&earlyLabel,&tailSlider,&tailLabel,&dopplerSlider,&dopplerLabel}) c->setEnabled(creative);
    for (int g=0;g<3;++g) {
        decaySliders[g].setEnabled(creative); decayLabels[g].setEnabled(creative);
        decaySliders[g].setTooltip("Creative only: scales the physical band RT60. Physical uses 1.0 and preserves this stored value.");
    }
    const int state = proc.getTargetRT60State();
    targetApply.setEnabled(state != 1 && proc.getLoadState() == 2); targetCancel.setEnabled(state == 1);
    const auto achieved = proc.getTargetRT60Achieved();
    targetResult.setText(state == 1 ? "Tracing..." : state == 5 ? "Enter a positive RT60 in seconds" : state == 4 ? "Cancelled / no measurable decay" : state >= 2
        ? (state == 3 ? "Unreachable; closest " : "Achieved ") + juce::String(achieved,2) + " s" : "Mid-band physical RT60",juce::dontSendNotification);
}
