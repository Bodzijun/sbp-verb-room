// Optional smoke test (target VerbWebVst3Smoke, not part of CTest): loads the BUILT VST3 binary as a host would, with
// VERB_UI=web, opens its editor and looks at the pixels of the editor window until the shell page shows its "ready"
// colours (dark page background + the emerald status line). It proves that the shipped binary (static WebView2 loader,
// embedded resources, factory) really opens the web editor. Usage: VerbWebVst3Smoke "<path to Verb Room.vst3>" [web|native]
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "../HostParamLayout.h"

#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivstmessage.h>
#include <pluginterfaces/vst/vstspeaker.h>

#include <windows.h>

#include <array>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

struct Shot { int w = 0, h = 0; std::vector<unsigned char> bgra; };

static bool grab(HWND hwnd, Shot& out) {
    RECT r{};
    if (!GetWindowRect(hwnd, &r)) return false;
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return false;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    constexpr UINT kRenderFullContent = 2; // PW_RENDERFULLCONTENT: captures DWM/WebView2 GPU content off-foreground
    if (!PrintWindow(hwnd, mem, kRenderFullContent))
        BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    out.w = w; out.h = h;
    out.bgra.assign((size_t)w * h * 4, 0);
    GetDIBits(mem, bmp, 0, (UINT)h, out.bgra.data(), &bi, DIB_RGB_COLORS);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return true;
}

static bool closeTo(const unsigned char* p, int r, int g, int b, int tol) {
    return std::abs(p[2] - r) <= tol && std::abs(p[1] - g) <= tol && std::abs(p[0] - b) <= tol;
}

struct WebShellProbe {
    bool hasChromeWindow = false;
    bool hasRenderWidget = false;
    bool hasTitle = false;
};

static BOOL CALLBACK enumWebChildProc(HWND child, LPARAM lp) {
    auto* st = reinterpret_cast<WebShellProbe*>(lp);
    if (!IsWindowVisible(child)) return TRUE;
    wchar_t cls[128]{};
    if (GetClassNameW(child, cls, 128) <= 0) return TRUE;
    if (wcscmp(cls, L"Chrome_WidgetWin_1") == 0) {
        st->hasChromeWindow = true;
        wchar_t title[512]{};
        if (GetWindowTextW(child, title, 512) > 0 && wcsstr(title, L"Verb Room") != nullptr)
            st->hasTitle = true;
    } else if (wcscmp(cls, L"Chrome_RenderWidgetHostHWND") == 0) {
        st->hasRenderWidget = true;
    }
    return TRUE;
}

static bool hasLoadedWebShell(HWND parent) {
    WebShellProbe st;
    EnumChildWindows(parent, enumWebChildProc, reinterpret_cast<LPARAM>(&st));
    return st.hasChromeWindow && st.hasRenderWidget && st.hasTitle;
}

static bool queryRawVst3ParameterInfo(const juce::String& vst3BundlePath,
                                        int paramIndex,
                                        Steinberg::Vst::ParameterInfo& outInfo,
                                        bool& outMatchedCount) {
    outMatchedCount = false;
    const juce::File root(vst3BundlePath);
    const juce::File dllFile = root.isDirectory()
        ? root.getChildFile("Contents/x86_64-win/Verb Room.vst3")
        : root;
    HMODULE mod = LoadLibraryW(dllFile.getFullPathName().toWideCharPointer());
    if (!mod) return false;
    using GetFactoryFn = Steinberg::IPluginFactory* (PLUGIN_API*)();
    auto getFactory = reinterpret_cast<GetFactoryFn>(GetProcAddress(mod, "GetPluginFactory"));
    bool ok = false;
    if (getFactory) {
        if (auto* factory = getFactory()) {
            const Steinberg::int32 nClasses = factory->countClasses();
            Steinberg::TUID compCid{};
            bool foundComp = false;
            for (Steinberg::int32 i = 0; i < nClasses; ++i) {
                Steinberg::PClassInfo ci{};
                if (factory->getClassInfo(i, &ci) == Steinberg::kResultOk
                    && std::strcmp(ci.category, "Audio Module Class") == 0) {
                    std::memcpy(compCid, ci.cid, sizeof(compCid));
                    foundComp = true;
                    break;
                }
            }
            Steinberg::Vst::IComponent* comp = nullptr;
            if (foundComp && factory->createInstance(compCid, Steinberg::Vst::IComponent::iid, (void**)&comp) == Steinberg::kResultOk && comp) {
                comp->initialize(nullptr);
                Steinberg::TUID ctrlCid{};
                Steinberg::Vst::IEditController* ctrl = nullptr;
                if (comp->getControllerClassId(ctrlCid) == Steinberg::kResultOk
                    && factory->createInstance(ctrlCid, Steinberg::Vst::IEditController::iid, (void**)&ctrl) == Steinberg::kResultOk && ctrl) {
                    ctrl->initialize(nullptr);
                    Steinberg::Vst::IConnectionPoint* cpComp = nullptr;
                    Steinberg::Vst::IConnectionPoint* cpCtrl = nullptr;
                    comp->queryInterface(Steinberg::Vst::IConnectionPoint::iid, (void**)&cpComp);
                    ctrl->queryInterface(Steinberg::Vst::IConnectionPoint::iid, (void**)&cpCtrl);
                    if (cpComp && cpCtrl) {
                        cpComp->connect(cpCtrl);
                        cpCtrl->connect(cpComp);
                    }
                    const Steinberg::int32 count = ctrl->getParameterCount();
                    outMatchedCount = (count == verbp::kVst3HostParamCount);
                    if (paramIndex >= 0 && paramIndex < count
                        && ctrl->getParameterInfo(paramIndex, outInfo) == Steinberg::kResultOk) {
                        ok = true;
                    }
                    if (cpCtrl && cpComp) {
                        cpCtrl->disconnect(cpComp);
                        cpComp->disconnect(cpCtrl);
                    }
                    if (cpCtrl) cpCtrl->release();
                    if (cpComp) cpComp->release();
                    ctrl->terminate();
                    ctrl->release();
                }
                comp->terminate();
                comp->release();
            }
            factory->release();
        }
    }
    FreeLibrary(mod);
    return ok;
}

static int runG8HostTest(juce::AudioPluginInstance& inst, const juce::String& vst3Path) {
    int passes = 0, fails = 0;
    auto check = [&](bool ok, const char* msg) {
        if (ok) ++passes;
        else { ++fails; std::printf("FAIL [G9 VST3]: %s\n", msg); }
    };

    const auto& params = inst.getParameters();
    check(params.size() == verbp::kVst3HostParamCount,
          "VST3 host sees 283 APVTS + 16 Mod Out + 4 Scene State + 1 VST3 Bypass = 304 parameters");
    auto* p0 = params.size() > 0 ? params[0] : nullptr;
    auto* pMakeup = params.size() > verbp::kParamIndexMakeup ? params[verbp::kParamIndexMakeup] : nullptr;
    auto* pLpath = params.size() > verbp::kParamIndexLastPath ? params[verbp::kParamIndexLastPath] : nullptr;
    auto* pBypass = params.size() > verbp::kVst3BypassParamIndex ? params[verbp::kVst3BypassParamIndex] : nullptr;
    check(p0 && p0->getName(64).contains("Source 1")
          && pMakeup && pMakeup->getName(64) == "Makeup"
          && pLpath && pLpath->getName(64).contains("Path")
          && pBypass && pBypass->getName(64) == "Bypass",
          "VST3 first 283 parameter slots preserve legacy positions and VST3 Bypass sits at 303");

    bool outParamsOk = params.size() == verbp::kVst3HostParamCount;
    for (int s = 0; s < verbp::kModOutParamCount && outParamsOk; ++s) {
        auto* prm = params[verbp::kModOutParamFirstIndex + s];
        if (!prm || prm->getName(64) != "Mod Out " + juce::String(s + 1)
            || !prm->isAutomatable()
            || prm->getCategory() != juce::AudioProcessorParameter::genericParameter
            || std::abs(prm->getDefaultValue() - 0.5f) > 1e-6f
            || std::abs(prm->getValue() - 0.5f) > 1e-6f) {
            outParamsOk = false;
        }
    }
    check(outParamsOk, "VST3 host sees Mod Out 1..16 at indices 283..298 as automatable genericParameter (neutral 0.5)");

    bool stateParamsOk = params.size() == verbp::kVst3HostParamCount;
    for (int s = 0; s < verbp::kSceneStateParamCount && stateParamsOk; ++s) {
        auto* prm = params[verbp::kSceneStateParamFirstIndex + s];
        if (!prm || prm->getName(64) != "Scene State " + juce::String(s + 1)
            || !prm->isAutomatable()
            || prm->getCategory() != juce::AudioProcessorParameter::genericParameter
            || std::abs(prm->getDefaultValue() - 0.0f) > 1e-6f
            || std::abs(prm->getValue() - 0.0f) > 1e-6f) {
            stateParamsOk = false;
        }
    }
    check(stateParamsOk, "VST3 host sees Scene State 1..4 at indices 299..302 as automatable genericParameter (default 0.0)");

    Steinberg::Vst::ParameterInfo mo1Info{};
    bool rawCountOk = false;
    const bool gotRawInfo = queryRawVst3ParameterInfo(vst3Path, verbp::kModOutParamFirstIndex, mo1Info, rawCountOk);
    if (gotRawInfo) {
        const juce::String mo1Title(juce::CharPointer_UTF16(reinterpret_cast<const juce::CharPointer_UTF16::CharType*>(mo1Info.title)));
        const juce::String mo1Short(juce::CharPointer_UTF16(reinterpret_cast<const juce::CharPointer_UTF16::CharType*>(mo1Info.shortTitle)));
        const juce::String mo1Units(juce::CharPointer_UTF16(reinterpret_cast<const juce::CharPointer_UTF16::CharType*>(mo1Info.units)));
        const bool canAuto = (mo1Info.flags & Steinberg::Vst::ParameterInfo::kCanAutomate) != 0;
        const bool isRO = (mo1Info.flags & Steinberg::Vst::ParameterInfo::kIsReadOnly) != 0;
        const bool isHidden = (mo1Info.flags & Steinberg::Vst::ParameterInfo::kIsHidden) != 0;
        const bool isBypass = (mo1Info.flags & Steinberg::Vst::ParameterInfo::kIsBypass) != 0;
        std::printf("VST3 ParameterInfo[283] id=0x%08x title=\"%s\" shortTitle=\"%s\" units=\"%s\" stepCount=%d default=%.3f flags=0x%x (kCanAutomate=%d kIsReadOnly=%d kIsHidden=%d kIsBypass=%d)\n",
                    (unsigned)mo1Info.id, mo1Title.toRawUTF8(), mo1Short.toRawUTF8(), mo1Units.toRawUTF8(),
                    (int)mo1Info.stepCount, mo1Info.defaultNormalizedValue, (unsigned)mo1Info.flags,
                    (int)canAuto, (int)isRO, (int)isHidden, (int)isBypass);
        check(rawCountOk && mo1Title == "Mod Out 1"
              && mo1Info.flags == Steinberg::Vst::ParameterInfo::kCanAutomate
              && canAuto && !isRO && !isHidden && !isBypass
              && std::abs(mo1Info.defaultNormalizedValue - 0.5) < 1e-6,
              "Raw VST3 IEditController::getParameterInfo reports mo1 flags == kCanAutomate (no kIsReadOnly/kIsHidden/kIsBypass)");
    } else {
        check(false, "Raw VST3 IEditController::getParameterInfo readable for mo1");
    }

    // Configure Creative mode + ModTarget::None route to hostOut=1 on driver X [0, 10] via VST3 state XML (<VST3PluginState><IComponent>)
    juce::MemoryBlock stateMb;
    inst.getStateInformation(stateMb);
    auto outerXml = juce::AudioProcessor::getXmlFromBinary(stateMb.getData(), (int)stateMb.getSize());
    auto* icompEl = outerXml ? outerXml->getChildByName("IComponent") : nullptr;
    juce::MemoryBlock innerMb;
    const bool hasInner = icompEl && innerMb.fromBase64Encoding(icompEl->getAllSubText());
    auto xml = hasInner ? juce::AudioProcessor::getXmlFromBinary(innerMb.getData(), (int)innerMb.getSize()) : nullptr;
    check(xml != nullptr && xml->getTagName() == "VerbState", "VST3 inner <IComponent> XML <VerbState> readable");
    if (xml) {
        for (auto* ch : xml->getChildIterator()) {
            const auto id = ch->getStringAttribute("id");
            if (id == "mode") ch->setAttribute("value", 1.0);
            if (id == "s1x") ch->setAttribute("value", 2.0);
        }
        while (auto* oldMod = xml->getChildByName("Modulation"))
            xml->removeChildElement(oldMod, true);
        auto* modEl = new juce::XmlElement("Modulation");
        auto* rtEl = new juce::XmlElement("Route");
        rtEl->setAttribute("enabled", 1);
        rtEl->setAttribute("object", 0);
        rtEl->setAttribute("driver", "x");
        rtEl->setAttribute("targetObject", -1);
        rtEl->setAttribute("target", "none");
        rtEl->setAttribute("hostOut", 1);
        rtEl->setAttribute("attackMs", 0.0);
        rtEl->setAttribute("releaseMs", 0.0);
        auto* cvEl = new juce::XmlElement("Curve");
        cvEl->setAttribute("inputMin", 0.0);
        cvEl->setAttribute("inputMax", 10.0);
        cvEl->setAttribute("outputMin", 0.0);
        cvEl->setAttribute("outputMax", 1.0);
        cvEl->setAttribute("invert", 0);
        cvEl->setAttribute("clamp", 1);
        auto* n0 = new juce::XmlElement("Node"); n0->setAttribute("x", 0.0); n0->setAttribute("y", 0.0);
        auto* n1 = new juce::XmlElement("Node"); n1->setAttribute("x", 1.0); n1->setAttribute("y", 1.0);
        cvEl->addChildElement(n0); cvEl->addChildElement(n1);
        rtEl->addChildElement(cvEl);
        modEl->addChildElement(rtEl);
        xml->addChildElement(modEl);

        juce::MemoryBlock modifiedInner;
        juce::AudioProcessor::copyXmlToBinary(*xml, modifiedInner);
        icompEl->deleteAllTextElements();
        icompEl->addTextElement(modifiedInner.toBase64Encoding());
        while (auto* ec = outerXml->getChildByName("IEditController"))
            outerXml->removeChildElement(ec, true);

        juce::MemoryBlock nextMb;
        juce::AudioProcessor::copyXmlToBinary(*outerXml, nextMb);
        inst.setStateInformation(nextMb.getData(), (int)nextMb.getSize());
    }

    struct VstHostListener final : juce::AudioProcessorParameter::Listener {
        std::atomic<int> count{0};
        std::atomic<float> last{-1.f};
        void parameterValueChanged(int, float v) override { last.store(v); count.fetch_add(1); }
        void parameterGestureChanged(int, bool) override {}
    } hostLst;

    auto* mo1 = params[verbp::kModOutParamFirstIndex];
    auto* pS1x = params[0];
    auto* pMode = [&]() -> juce::AudioProcessorParameter* {
        for (auto* prm : params)
            if (prm && prm->getName(64) == "Mode") return prm;
        return nullptr;
    }();
    mo1->addListener(&hostLst);

    // Run audio processing on a real non-message audio thread so JUCE's VST3 wrapper routes changes via data.outputParameterChanges!
    auto runAudioBlocks = [&](int blocks) {
        std::thread audioThread([&] {
            juce::AudioBuffer<float> buf(std::max(2, inst.getTotalNumOutputChannels()), 256);
            juce::MidiBuffer midi;
            for (int b = 0; b < blocks; ++b) {
                buf.clear();
                inst.processBlock(buf, midi);
            }
        });
        audioThread.join();
    };

    // The wrapper loads the room asynchronously. Pump audio and messages until it publishes a valid Mod Out.
    const double readyDeadline = juce::Time::getMillisecondCounterHiRes() + 20000.0;
    do {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(25);
        runAudioBlocks(70); // 373 ms of stream time for the Creative blend to settle
    } while (juce::Time::getMillisecondCounterHiRes() < readyDeadline &&
             (std::abs(mo1->getValue() - 0.2f) >= 0.02f || hostLst.count.load() == 0));
    const float moAtX2 = mo1->getValue();
    check(std::abs(moAtX2 - 0.2f) < 0.02f && hostLst.count.load() > 0,
          "VST3 outputParameterChanges updates host Mod Out 1 to ~0.2 for s1x=2 on audio thread");

    // Move s1x via host parameter to x=8.0 (query exact normalized mapping via parameter text/parser)
    const float normX8 = std::clamp(pS1x->getValueForText("8.0"), 0.0f, 1.0f);
    pS1x->setValueNotifyingHost(normX8);
    runAudioBlocks(12);
    const float moAtX8 = mo1->getValue();
    check(std::abs(moAtX8 - 0.8f) < 0.02f, "VST3 outputParameterChanges tracks s1x=8.0 -> Mod Out 1 ~ 0.8 on host");

    // Host echo write via inputParameterChanges is ignored by plugin without corrupting output or causing feedback
    mo1->setValueNotifyingHost(0.11f);
    runAudioBlocks(4);
    const float normX9 = std::clamp(pS1x->getValueForText("9.0"), 0.0f, 1.0f);
    pS1x->setValueNotifyingHost(normX9);
    runAudioBlocks(12);
    check(std::abs(mo1->getValue() - 0.9f) < 0.02f, "VST3 Mod Out stays immune to host echo writes and continues tracking 0.9");

    // Switch back to Physical -> host sees smooth settle back to 0.5 (~373ms)
    check(pMode != nullptr, "VST3 host finds Mode parameter");
    if (pMode) {
        pMode->setValueNotifyingHost(0.0f);
        runAudioBlocks(80);
        check(std::abs(mo1->getValue() - 0.5f) < 1e-4f, "VST3 Physical mode returns host Mod Out 1 to 0.5 neutral");
    }

    mo1->removeListener(&hostLst);
    std::printf("FINAL G8 VST3 host smoke: %d pass, %d fail (mo@2=%.4f, mo@8=%.4f)\n",
                passes, fails, moAtX2, moAtX8);
    return fails ? 1 : 0;
}

static int runWideHostTest(juce::AudioPluginInstance& inst, const juce::String& vst3Path) {
    int passes = 0, fails = 0;
    auto check = [&](bool ok, const char* msg) {
        if (ok) ++passes;
        else { ++fails; std::printf("FAIL [H2 VST3 wide-host]: %s\n", msg); }
    };

    // 1. Raw VST3 IAudioProcessor::setBusArrangements / getBusArrangement with wide buses
    {
        const juce::File root(vst3Path);
        const juce::File dllFile = root.isDirectory()
            ? root.getChildFile("Contents/x86_64-win/Verb Room.vst3")
            : root;
        HMODULE mod = LoadLibraryW(dllFile.getFullPathName().toWideCharPointer());
        using GetFactoryFn = Steinberg::IPluginFactory* (PLUGIN_API*)();
        auto* getFactory = mod ? reinterpret_cast<GetFactoryFn>(GetProcAddress(mod, "GetPluginFactory")) : nullptr;
        Steinberg::IPluginFactory* factory = getFactory ? getFactory() : nullptr;
        Steinberg::TUID compCid{};
        bool foundComp = false;
        if (factory) {
            const Steinberg::int32 nClasses = factory->countClasses();
            for (Steinberg::int32 i = 0; i < nClasses; ++i) {
                Steinberg::PClassInfo ci{};
                if (factory->getClassInfo(i, &ci) == Steinberg::kResultOk
                    && std::strcmp(ci.category, "Audio Module Class") == 0) {
                    std::memcpy(compCid, ci.cid, sizeof(compCid));
                    foundComp = true;
                    break;
                }
            }
            Steinberg::Vst::IComponent* comp = nullptr;
            if (foundComp && factory->createInstance(compCid, Steinberg::Vst::IComponent::iid, (void**)&comp) == Steinberg::kResultOk && comp) {
                comp->initialize(nullptr);
                Steinberg::Vst::IAudioProcessor* ap = nullptr;
                comp->queryInterface(Steinberg::Vst::IAudioProcessor::iid, (void**)&ap);
                check(ap != nullptr, "Raw VST3 IAudioProcessor queried");
                if (ap) {
                    auto tryArr = [&](Steinberg::Vst::SpeakerArrangement inArr, Steinberg::Vst::SpeakerArrangement outArr, const char* label, bool expectOk) {
                        Steinberg::Vst::SpeakerArrangement ins[1] = {inArr}, outs[1] = {outArr};
                        const auto res = ap->setBusArrangements(ins, 1, outs, 1);
                        Steinberg::Vst::SpeakerArrangement gotIn = 0, gotOut = 0;
                        ap->getBusArrangement(Steinberg::Vst::kInput, 0, gotIn);
                        ap->getBusArrangement(Steinberg::Vst::kOutput, 0, gotOut);
                        std::printf("  raw setBusArrangements(%s): res=%d gotIn=0x%llx gotOut=0x%llx\n",
                                    label, (int)res, (unsigned long long)gotIn, (unsigned long long)gotOut);
                        if (expectOk)
                            check(res == Steinberg::kResultOk && gotIn == inArr && gotOut == outArr, label);
                        else
                            check(res != Steinberg::kResultOk, label);
                    };
                    tryArr(Steinberg::Vst::SpeakerArr::kAmbi7thOrderACN, Steinberg::Vst::SpeakerArr::kAmbi7thOrderACN, "64ch kAmbi7thOrderACN in/out accepted", true);
                    tryArr(Steinberg::Vst::SpeakerArr::kAmbi7thOrderACN, Steinberg::Vst::SpeakerArr::kStereo, "64ch in / stereo out accepted", true);
                    tryArr(0xFFFFFFFFull, 0xFFFFFFFFull, "32ch bitmask in/out accepted", true);
                    tryArr(Steinberg::Vst::SpeakerArr::kAmbi5thOrderACN, Steinberg::Vst::SpeakerArr::kAmbi5thOrderACN, "36ch kAmbi5thOrderACN in/out accepted", true);
                    tryArr(Steinberg::Vst::SpeakerArr::kAmbi7thOrderACN, Steinberg::Vst::SpeakerArr::kEmpty, "64ch in / 0 out refused", false);
                    using namespace Steinberg::Vst;
                    check(comp->getBusCount(kAudio, kOutput) == 4, "Raw VST3 exposes Room and three auxiliaries");
                    SpeakerArrangement in[] = {SpeakerArr::kStereo};
                    SpeakerArrangement out[] = {SpeakerArr::k51, SpeakerArr::k51, SpeakerArr::k51, SpeakerArr::k51};
                    check(ap->setBusArrangements(in, 1, out, 4) == Steinberg::kResultOk, "Raw VST3 negotiates all four 5.1 layouts before activation");
                    check(comp->activateBus(kAudio, kInput, 0, true) == Steinberg::kResultOk, "Raw VST3 activates input");
                    for (int bus = 0; bus < 4; ++bus)
                        check(comp->activateBus(kAudio, kOutput, bus, true) == Steinberg::kResultOk, "Raw VST3 activates a 5.1 output");
                    out[2] = SpeakerArr::kStereo;
                    check(ap->setBusArrangements(in, 1, out, 4) != Steinberg::kResultOk, "Raw VST3 rejects a mismatched active stem layout");
                    for (int bus = 1; bus < 4; ++bus)
                        check(comp->activateBus(kAudio, kOutput, bus, false) == Steinberg::kResultOk, "Raw VST3 deactivates an auxiliary");
                    std::fill(std::begin(out), std::end(out), SpeakerArr::kAmbi7thOrderACN);
                    check(ap->setBusArrangements(in, 1, out, 4) == Steinberg::kResultOk, "Raw VST3 negotiates 64 channels with auxiliaries inactive");
                    check(comp->activateBus(kAudio, kOutput, 1, true) != Steinberg::kResultOk,
                          "Raw VST3 refuses to activate an auxiliary when Room already uses 64 channels");
                    check(comp->getBusCount(kAudio, kInput) == 32, "Raw VST3 exposes Sources and 31 auxiliaries");
                    tryArr(SpeakerArr::k51, SpeakerArr::kStereo, "Legacy one-in/one-out negotiates a 5.1 input", true);
                    BusInfo busInfo{};
                    check(comp->getBusInfo(kAudio, kInput, 1, busInfo) == Steinberg::kResultOk
                          && busInfo.channelCount == 6 && busInfo.busType == kAux
                          && !(busInfo.flags & BusInfo::kDefaultActive),
                          "Omitted input inherits the main arrangement and is disabled by default");
                    check(comp->activateBus(kAudio, kInput, 2, true) == Steinberg::kResultOk
                          && comp->activateBus(kAudio, kOutput, 1, true) == Steinberg::kResultOk,
                          "Raw VST3 independently activates a sparse 5.1 input and stereo stem");
                    SpeakerArrangement stem = 0;
                    check(ap->getBusArrangement(kOutput, 1, stem) == Steinberg::kResultOk && stem == SpeakerArr::kStereo,
                          "Aux input activation preserves the stem arrangement");
                    check(comp->activateBus(kAudio, kInput, 0, false) == Steinberg::kResultOk
                          && comp->activateBus(kAudio, kInput, 0, true) == Steinberg::kResultOk,
                          "Host can mute the main input while the aux stays active");
                    SpeakerArrangement extInputs[] = {SpeakerArr::kStereo, SpeakerArr::kEmpty, SpeakerArr::k51};
                    SpeakerArrangement extOutputs[] = {SpeakerArr::kStereo};
                    check(ap->setBusArrangements(extInputs, 3, extOutputs, 1) != Steinberg::kResultOk,
                          "Raw VST3 rejects a mismatched active input layout");
                    check(comp->activateBus(kAudio, kInput, 2, false) == Steinberg::kResultOk
                          && comp->activateBus(kAudio, kOutput, 1, false) == Steinberg::kResultOk,
                          "Raw VST3 deactivates sparse input and output");
                    tryArr(SpeakerArr::kAmbi7thOrderACN, SpeakerArr::kStereo, "64 input channels fit the budget by themselves", true);
                    check(comp->activateBus(kAudio, kInput, 1, true) != Steinberg::kResultOk
                          && comp->activateBus(kAudio, kOutput, 1, true) == Steinberg::kResultOk,
                          "Rejected input activation rolls back without preventing a stem activation");
                    comp->activateBus(kAudio, kOutput, 1, false);
                    tryArr(SpeakerArr::kStereo, SpeakerArr::kStereo, "Raw VST3 switches to stereo for processing", true);
                    const bool sparseActive = comp->activateBus(kAudio, kInput, 2, true) == Steinberg::kResultOk;
                    ProcessSetup settings{};
                    settings.processMode = kRealtime;
                    settings.symbolicSampleSize = kSample32;
                    settings.maxSamplesPerBlock = 256;
                    settings.sampleRate = 48000.;
                    bool heard = false;
                    if (sparseActive && ap->setupProcessing(settings) == Steinberg::kResultOk
                        && comp->setActive(true) == Steinberg::kResultOk) {
                        ap->setProcessing(true);
                        float left[256]{}, right[256]{}, silent[256]{}, outL[256]{}, outR[256]{};
                        float* mainChannels[] = {left, right};
                        float* auxChannels[] = {silent, silent};
                        float* roomChannels[] = {outL, outR};
                        AudioBusBuffers inputBuffers[3]{}, outputBuffers[1]{};
                        for (auto& bus : inputBuffers) bus.numChannels = 2;
                        inputBuffers[0].channelBuffers32 = mainChannels;
                        inputBuffers[1].channelBuffers32 = nullptr; // host provides no buffers for inactive Sources 2
                        inputBuffers[2].channelBuffers32 = auxChannels;
                        outputBuffers[0].numChannels = 2;
                        outputBuffers[0].channelBuffers32 = roomChannels;
                        ProcessData data;
                        data.processMode = kRealtime;
                        data.symbolicSampleSize = kSample32;
                        data.numSamples = 256;
                        data.numInputs = 3;
                        data.numOutputs = 1;
                        data.inputs = inputBuffers;
                        data.outputs = outputBuffers;
                        left[0] = .125f;
                        const double deadline = juce::Time::getMillisecondCounterHiRes() + 5000.;
                        while (!heard && juce::Time::getMillisecondCounterHiRes() < deadline) {
                            if (ap->process(data) != Steinberg::kResultOk) break;
                            heard = std::any_of(std::begin(outL), std::end(outL), [](float x) { return std::abs(x) > 1.e-6f; });
                            if (!heard) juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
                        }
                        ap->setProcessing(false);
                        comp->setActive(false);
                    }
                    check(heard, "Raw VST3 processes audio across an inactive input with no buffer");
                    ap->release();
                }
                comp->terminate();
                comp->release();
            }
            factory->release();
        } else {
            check(false, "Raw VST3 plugin factory loaded");
        }
        if (mod) FreeLibrary(mod);
    }

    // 2. Hosted VST3 processing via JUCE VST3PluginFormat at 64 in / 64 out (REAPER 64ch mask = ambisonic(7))
    inst.releaseResources();
    juce::AudioProcessor::BusesLayout lay64;
    lay64.inputBuses.add(juce::AudioChannelSet::ambisonic(7));
    lay64.outputBuses.add(juce::AudioChannelSet::ambisonic(7));
    while (lay64.inputBuses.size() < inst.getBusCount(true)) lay64.inputBuses.add(juce::AudioChannelSet::disabled());
    while (lay64.outputBuses.size() < 4) lay64.outputBuses.add(juce::AudioChannelSet::disabled());
    const bool set64Ok = inst.setBusesLayout(lay64);
    check(set64Ok && inst.getTotalNumInputChannels() == 64 && inst.getTotalNumOutputChannels() == 64,
          "VST3PluginFormat sets 64 in / 64 out cleanly");
    inst.prepareToPlay(48000.0, 256);

    auto waitReadySound = [&](int timeoutMs, int probeOutCh, int bufChannels) {
        const double deadline = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
        juce::AudioBuffer<float> b(bufChannels, 256);
        juce::MidiBuffer m;
        while (juce::Time::getMillisecondCounterHiRes() < deadline) {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(25);
            double eProbe = 0.0;
            for (int k = 0; k < 4; ++k) {
                b.clear();
                if (k == 0) b.setSample(0, 0, 1.0f);
                inst.processBlock(b, m);
                for (int i = 0; i < 256; ++i) eProbe += (double)b.getSample(probeOutCh, i) * b.getSample(probeOutCh, i);
            }
            if (eProbe > 1e-12) {
                for (int flush = 0; flush < 30; ++flush) { b.clear(); inst.processBlock(b, m); }
                return true;
            }
        }
        return false;
    };
    const bool readyStereo = waitReadySound(5000, 0, 64);

    // Stereo default on 64/64 -> ch 0..1 active, ch 2..63 silent
    {
        juce::AudioBuffer<float> b(64, 256);
        juce::MidiBuffer m;
        std::array<double, 64> energy{};
        bool fin = true;
        for (int blk = 0; blk < 24; ++blk) {
            b.clear();
            if (blk == 0) b.setSample(0, 0, 1.0f);
            inst.processBlock(b, m);
            for (int c = 0; c < 64; ++c)
                for (int i = 0; i < 256; ++i) {
                    const float v = b.getSample(c, i);
                    fin &= std::isfinite(v);
                    energy[(size_t)c] += (double)v * v;
                }
        }
        double rest = 0.0;
        for (int c = 2; c < 64; ++c) rest += energy[(size_t)c];
        std::printf("  hosted 64/64 stereo: ready=%d e0=%.6g e1=%.6g rest2..63=%.6g\n",
                    (int)readyStereo, energy[0], energy[1], rest);
        check(readyStereo && fin && energy[0] > 1e-6 && energy[1] > 1e-6 && rest == 0.0,
              "VST3 64/64 Stereo renders ch 1..2 and keeps ch 3..64 silent");
    }

    // Switch output layout in VST3 state to AmbiX3 (layout=11) -> 16 channels active, 17..64 silent
    juce::MemoryBlock stateMb;
    inst.getStateInformation(stateMb);
    auto outerXml = juce::AudioProcessor::getXmlFromBinary(stateMb.getData(), (int)stateMb.getSize());
    auto* icompEl = outerXml ? outerXml->getChildByName("IComponent") : nullptr;
    juce::MemoryBlock innerMb;
    auto xml = (icompEl && innerMb.fromBase64Encoding(icompEl->getAllSubText()))
               ? juce::AudioProcessor::getXmlFromBinary(innerMb.getData(), (int)innerMb.getSize()) : nullptr;
    check(xml != nullptr && xml->getTagName() == "VerbState", "VST3 inner VerbState readable for AmbiX3 check");
    if (xml) {
        if (auto* outEl = xml->getChildByName("Output")) {
            outEl->setAttribute("layout", 11);
            outEl->removeAttribute("dryFoldDown"); // this fixture measures the legacy k -> k dry path
        } else {
            auto* o = new juce::XmlElement("Output");
            o->setAttribute("layout", 11);
            xml->addChildElement(o);
        }
        juce::MemoryBlock modInner;
        juce::AudioProcessor::copyXmlToBinary(*xml, modInner);
        icompEl->deleteAllTextElements();
        icompEl->addTextElement(modInner.toBase64Encoding());
        while (auto* ec = outerXml->getChildByName("IEditController"))
            outerXml->removeChildElement(ec, true);
        juce::MemoryBlock nextMb;
        juce::AudioProcessor::copyXmlToBinary(*outerXml, nextMb);
        inst.setStateInformation(nextMb.getData(), (int)nextMb.getSize());
    }
    const bool readyAmbi = waitReadySound(30000, 15, 64);
    {
        juce::AudioBuffer<float> b(64, 256);
        juce::MidiBuffer m;
        std::array<double, 64> energy{};
        bool fin = true;
        for (int blk = 0; blk < 24; ++blk) {
            b.clear();
            if (blk == 0) b.setSample(0, 0, 1.0f);
            inst.processBlock(b, m);
            for (int c = 0; c < 64; ++c)
                for (int i = 0; i < 256; ++i) {
                    const float v = b.getSample(c, i);
                    fin &= std::isfinite(v);
                    energy[(size_t)c] += (double)v * v;
                }
        }
        int silent16 = 0;
        for (int c = 0; c < 16; ++c) if (!(energy[(size_t)c] > 1e-12)) ++silent16;
        double rest = 0.0;
        for (int c = 16; c < 64; ++c) rest += energy[(size_t)c];
        std::printf("  hosted 64/64 AmbiX3: ready=%d silent16=%d e0=%.6g e15=%.6g rest16..63=%.6g\n",
                    (int)readyAmbi, silent16, energy[0], energy[15], rest);
        check(readyAmbi && fin && silent16 == 0 && rest == 0.0,
              "VST3 64/64 AmbiX3 renders ch 1..16 and keeps ch 17..64 silent");
    }

    // Verify Positioned dry OFF raw k->k channel order on 64/64 VST3 wrapper (ch 25 -> ch 25)
    auto setNorm = [&](const char* name, float v) {
        for (auto* prm : inst.getParameters())
            if (prm && prm->getName(64) == name) { prm->setValueNotifyingHost(v); break; }
    };
    setNorm("Positioned Dry", 0.0f);
    setNorm("Dry/Wet Mix", 0.0f);
    {
        juce::AudioBuffer<float> b(64, 256);
        juce::MidiBuffer m;
        for (int blk = 0; blk < 16; ++blk) {
            b.clear();
            inst.processBlock(b, m);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
        }
        b.clear();
        b.setSample(25, 0, 0.8f);
        inst.processBlock(b, m);
        double other16_63 = 0.0;
        for (int c = 16; c < 64; ++c)
            if (c != 25)
                for (int i = 0; i < 256; ++i) other16_63 = std::max(other16_63, (double)std::abs(b.getSample(c, i)));
        std::printf("  hosted 64/64 raw dry ch25: out25=%.5f other16_63=%.5e\n", b.getSample(25, 0), other16_63);
        check(std::abs(b.getSample(25, 0) - 0.8f) < 1e-4f && other16_63 < 1e-5,
              "VST3 64/64 raw dry k->k maps host ch 26 -> host out 26 unscrambled");
    }

    // Also test 36ch AmbiX5 symmetric layout through VST3PluginFormat (ambisonic(5) = 36ch, > 32ch wrapper check)
    {
        setNorm("Positioned Dry", 1.0f);
        setNorm("Dry/Wet Mix", 1.0f);
        inst.releaseResources();
        juce::AudioProcessor::BusesLayout lay36;
        lay36.inputBuses.add(juce::AudioChannelSet::ambisonic(5));
        lay36.outputBuses.add(juce::AudioChannelSet::ambisonic(5));
        while (lay36.inputBuses.size() < inst.getBusCount(true)) lay36.inputBuses.add(juce::AudioChannelSet::disabled());
        while (lay36.outputBuses.size() < 4) lay36.outputBuses.add(juce::AudioChannelSet::disabled());
        const bool set36Ok = inst.setBusesLayout(lay36);
        check(set36Ok && inst.getTotalNumInputChannels() == 36 && inst.getTotalNumOutputChannels() == 36,
              "VST3PluginFormat switches cleanly 64/64 -> 36/36 (>32ch) without error");
        inst.prepareToPlay(48000.0, 256);
        setNorm("Positioned Dry", 1.0f);
        setNorm("Dry/Wet Mix", 1.0f);
        const bool ready36 = waitReadySound(30000, 15, 36);
        juce::AudioBuffer<float> b(36, 256);
        juce::MidiBuffer m;
        std::array<double, 36> energy{};
        bool fin = true;
        for (int blk = 0; blk < 24; ++blk) {
            b.clear();
            if (blk == 0) b.setSample(0, 0, 1.0f);
            inst.processBlock(b, m);
            for (int c = 0; c < 36; ++c)
                for (int i = 0; i < 256; ++i) {
                    const float v = b.getSample(c, i);
                    fin &= std::isfinite(v);
                    energy[(size_t)c] += (double)v * v;
                }
        }
        int silent16 = 0;
        for (int c = 0; c < 16; ++c) if (!(energy[(size_t)c] > 1e-12)) ++silent16;
        double rest = 0.0;
        for (int c = 16; c < 36; ++c) rest += energy[(size_t)c];
        std::printf("  hosted 36/36 AmbiX3: ready=%d silent16=%d rest16..35=%.6g\n", (int)ready36, silent16, rest);
        check(ready36 && fin && silent16 == 0 && rest == 0.0,
              "VST3 36/36 AmbiX3 renders ch 1..16 and keeps ch 17..36 silent");
    }

    inst.releaseResources();
    auto stems = inst.getBusesLayout();
    stems.inputBuses.set(0, juce::AudioChannelSet::stereo());
    for (int bus = 0; bus < 4; ++bus) stems.outputBuses.set(bus, juce::AudioChannelSet::stereo());
    // Negotiate the new width with Room active before requesting aux activation.
    auto roomOnly = stems;
    for (int bus = 1; bus < 4; ++bus) roomOnly.outputBuses.set(bus, juce::AudioChannelSet::disabled());
    const bool stereoReady = inst.setBusesLayout(roomOnly);
    if (stereoReady) {
        inst.prepareToPlay(48000.0, 256);
        inst.releaseResources();
    }
    stems.inputBuses.set(2, juce::AudioChannelSet::stereo());
    const bool stemsReady = stereoReady && inst.setBusesLayout(stems)
        && inst.getTotalNumInputChannels() == 4 && inst.getTotalNumOutputChannels() == 8;
    check(stemsReady, "VST3PluginFormat enables a sparse stereo input and four stereo output buses");
    if (stemsReady) {
        juce::MemoryBlock legacy;
        juce::File("plugin/fixtures/source-stems/0.4.0-three-sources.state").loadFileAsData(legacy);
        auto sourceState = juce::AudioProcessor::getXmlFromBinary(legacy.getData(), (int)legacy.getSize());
        auto* sources = sourceState ? sourceState->getChildByName("Sources") : nullptr;
        auto* first = sources ? sources->getFirstChildElement() : nullptr;
        check(first != nullptr, "VST3 stem smoke reads the three-source fixture");
        if (first) {
            first->setAttribute("stem", 3);
            first->setAttribute("firstIn", 4);
            const auto loadSourceState = [&] {
                juce::MemoryBlock raw, wrapped;
                juce::AudioProcessor::copyXmlToBinary(*sourceState, raw);
                juce::XmlElement hostState("VST3PluginState");
                hostState.createNewChildElement("IComponent")->addTextElement(raw.toBase64Encoding());
                juce::AudioProcessor::copyXmlToBinary(hostState, wrapped);
                inst.setStateInformation(wrapped.getData(), (int)wrapped.getSize());
            };
            inst.prepareToPlay(48000.0, 256);
            loadSourceState();
            juce::AudioBuffer<float> buffer(8, 256);
            juce::MidiBuffer midi;
            const double end = juce::Time::getMillisecondCounterHiRes() + 15000.;
            bool isolated = false;
            while (!isolated && juce::Time::getMillisecondCounterHiRes() < end) {
                juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
                float otherPeak = 0.f, stemPeak = 0.f;
                for (int b = 0; b < 32; ++b) {
                    buffer.clear();
                    if (b == 0) buffer.setSample(2, 0, .125f);
                    inst.processBlock(buffer, midi);
                    for (int c = 0; c < 8; ++c) {
                        auto& peak = c >= 6 ? stemPeak : otherPeak;
                        peak = std::max(peak, buffer.getMagnitude(c, 0, 256));
                    }
                }
                isolated = stemPeak > 1e-6f && otherPeak == 0.f;
            }
            check(isolated, "Hosted VST3 routes a project source from Sources 3 only to Stem 4");

            sourceState->getChildByName("Output")->setAttribute("dryFoldDown", 1);
            sourceState->getChildByAttribute("id", "spatialDry")->setAttribute("value", 0);
            sourceState->getChildByAttribute("id", "mix")->setAttribute("value", 0);
            loadSourceState();
            const double dryDeadline = juce::Time::getMillisecondCounterHiRes() + 15000.;
            constexpr float expected = .125f * .70710678118654752440f;
            bool folded = false;
            while (!folded && juce::Time::getMillisecondCounterHiRes() < dryDeadline) {
                juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
                buffer.clear();
                buffer.setSample(2, 0, .125f);
                inst.processBlock(buffer, midi);
                folded = std::abs(buffer.getSample(6, 0) - expected) < 1e-6f
                    && std::abs(buffer.getSample(7, 0) - expected) < 1e-6f;
                for (int c = 0; c < 6; ++c)
                    folded &= buffer.getMagnitude(c, 0, 256) == 0.f;
            }
            check(folded, "Hosted VST3 folds the mono source from Sources 3 into Stem 4 L/R at -3 dB");
        }
    }

    std::printf("FINAL H2 VST3 wide-host smoke: %d pass, %d fail\n", passes, fails);
    return fails ? 1 : 0;
}

// V04e: the VST3 exposes an event OUTPUT bus (producesMidi) without changing the audio buses or the 299 parameters, and
// MIDI generated by a route reaches the host through the VST3 wrapper. With `expect-none` (an older build) the same
// project must load, process and save without crashing and produce no MIDI.
struct V04ePlayingHead : juce::AudioPlayHead {
    int64_t samples = 0;
    juce::Optional<PositionInfo> getPosition() const override {
        PositionInfo p; p.setIsPlaying(true); p.setTimeInSamples(samples); p.setTimeInSeconds((double)samples / 48000.0); return p;
    }
};
static int runMidiBusTest(juce::AudioPluginInstance& inst, const juce::String& statePath, bool expectMidi) {
    int passes = 0, fails = 0;
    auto ck = [&](bool ok, const char* msg) { if (ok) { ++passes; std::printf("PASS [V04e VST3 midi-bus]: %s\n", msg); } else { ++fails; std::printf("FAIL [V04e VST3 midi-bus]: %s\n", msg); } };
    std::printf("producesMidi=%d acceptsMidi=%d isMidiEffect=%d buses in=%d out=%d channels in=%d out=%d parameters=%d\n",
                (int)inst.producesMidi(), (int)inst.acceptsMidi(), (int)inst.isMidiEffect(), inst.getBusCount(true), inst.getBusCount(false),
                inst.getTotalNumInputChannels(), inst.getTotalNumOutputChannels(), inst.getParameters().size());
    ck(inst.producesMidi() == expectMidi && !inst.acceptsMidi() && !inst.isMidiEffect(), expectMidi ? "event output bus present (producesMidi), no MIDI input, not a MIDI effect" : "older build: no MIDI bus");
    ck(inst.getBusCount(true) == (expectMidi ? 32 : 1) && inst.getBusCount(false) == (expectMidi ? 4 : 1)
       && inst.getTotalNumInputChannels() == 2 && inst.getTotalNumOutputChannels() == 2,
       "one stereo input and one active stereo output by default");
    if (expectMidi) {
        bool names = inst.getBusCount(false) == 4 && inst.getBusCount(true) >= 2;
        for (int bus = 0; names && bus < 4; ++bus)
            names = inst.getBus(false, bus)->getName() == "Out " + juce::String(bus + 1);
        names = names && inst.getBus(true, 0)->getName() == "Sources" && inst.getBus(true, 1)->getName() == "Sources 2";
        ck(names, "VST3 exposes Out 1-4 and the existing Sources input names");
    }
    // The hosted VST3 lists 283 APVTS + 16 Mod Out + 4 Scene State + 1 wrapper Bypass = 304 (older build without expectMidi: 300).
    const int expectedHostCount = expectMidi ? verbp::kVst3HostParamCount : (verbp::kApvtsParamCount + verbp::kModOutParamCount + 1);
    const int expectedBypassIdx = expectMidi ? verbp::kVst3BypassParamIndex : (verbp::kApvtsParamCount + verbp::kModOutParamCount);
    ck(inst.getParameters().size() == expectedHostCount && inst.getParameters()[expectedBypassIdx]->getName(64) == "Bypass"
       && inst.getParameters()[verbp::kModOutParamFirstIndex]->getName(64) == "Mod Out 1"
       && inst.getParameters()[verbp::kModOutParamLastIndex]->getName(64) == "Mod Out 16"
       && (!expectMidi || (inst.getParameters()[verbp::kSceneStateParamFirstIndex]->getName(64) == "Scene State 1"
                           && inst.getParameters()[verbp::kSceneStateParamLastIndex]->getName(64) == "Scene State 4")),
       "host parameter list: 283 APVTS + Mod Out 1..16 (283..298) + Scene State 1..4 (299..302) + wrapper Bypass (303)");
    if (statePath.isNotEmpty()) {
        juce::MemoryBlock st;
        ck(juce::File(statePath).loadFileAsData(st) && st.getSize() > 0, "project with MIDI routes read from disk");
        // A hosted VST3 takes its state as <VST3PluginState><IComponent>base64</IComponent>: the component chunk is
        // exactly what the plugin's getStateInformation wrote (what a DAW project stores).
        juce::XmlElement wrapped("VST3PluginState");
        wrapped.createNewChildElement("IComponent")->addTextElement(st.toBase64Encoding());
        juce::MemoryBlock hostState;
        juce::AudioProcessor::copyXmlToBinary(wrapped, hostState);
        inst.setStateInformation(hostState.getData(), (int)hostState.getSize());
    }
    for (auto* prm : inst.getParameters())
        if (prm && prm->getName(64) == "Mode") prm->setValueNotifyingHost(1.0f);
    juce::AudioBuffer<float> audio(2, 256);
    int events = 0, cc = 0, notes = 0;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    int blocks = 0;
    V04ePlayingHead head;  // route MIDI runs while the host transport plays (the wrapper forwards kPlaying)
    inst.setPlayHead(&head);
    while (juce::Time::getMillisecondCounterHiRes() - t0 < 20000) {  // the room loads asynchronously: process until it runs
        juce::MidiBuffer midi;
        audio.clear();
        inst.processBlock(audio, midi);
        head.samples += 256;
        ++blocks;
        for (const auto meta : midi) { ++events; const int st = meta.data[0] & 0xF0; cc += st == 0xB0; notes += st == 0x90 || st == 0x80; }
        juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
        if (blocks >= 400 && (events > 0 || !expectMidi || statePath.isEmpty())) break;
    }
    std::printf("MIDI events out of the hosted VST3 over %d blocks: %d (CC %d, note on/off %d)\n", blocks, events, cc, notes);
    if (statePath.isNotEmpty())
        ck(expectMidi ? (events > 0 && cc > 0) : events == 0, expectMidi ? "route MIDI (CC) reaches the host through the VST3 event output bus" : "older build produces no MIDI from a project with MIDI routes");
    else
        ck(events == 0, "default project: no MIDI events");
    inst.setPlayHead(nullptr);
    juce::MemoryBlock saved;
    inst.getStateInformation(saved);
    ck(saved.getSize() > 0, "state saves after processing");
    juce::MemoryBlock component;
    if (auto outer = juce::AudioProcessor::getXmlFromBinary(saved.getData(), (int)saved.getSize()))
        if (auto* ic = outer->getChildByName("IComponent")) component.fromBase64Encoding(ic->getAllSubText());
    if (auto xml = juce::AudioProcessor::getXmlFromBinary(component.getData(), (int)component.getSize())) {
        int routes = 0, midiBlocks = 0; juce::String modeValue = "?";
        if (auto* mod = xml->getChildByName("Modulation")) for (auto* rt : mod->getChildIterator()) { ++routes; midiBlocks += rt->getChildByName("Midi") != nullptr; }
        for (auto* prm : xml->getChildIterator()) if (prm->getStringAttribute("id") == "mode") modeValue = prm->getStringAttribute("value");
        std::printf("saved state: mode=%s routes=%d with MIDI=%d\n", modeValue.toRawUTF8(), routes, midiBlocks);
    }
    std::printf("FINAL V04e VST3 midi-bus smoke: %d pass, %d fail\n", passes, fails);
    return fails ? 1 : 0;
}

static bool queryAllRawVst3Parameters(const juce::String& vst3BundlePath,
                                      std::vector<Steinberg::Vst::ParameterInfo>& outInfos) {
    outInfos.clear();
    const juce::File root(vst3BundlePath);
    const juce::File dllFile = root.isDirectory()
        ? root.getChildFile("Contents/x86_64-win/Verb Room.vst3")
        : root;
    HMODULE mod = LoadLibraryW(dllFile.getFullPathName().toWideCharPointer());
    if (!mod) return false;
    using GetFactoryFn = Steinberg::IPluginFactory* (PLUGIN_API*)();
    auto getFactory = reinterpret_cast<GetFactoryFn>(GetProcAddress(mod, "GetPluginFactory"));
    bool ok = false;
    if (getFactory) {
        if (auto* factory = getFactory()) {
            const Steinberg::int32 nClasses = factory->countClasses();
            Steinberg::TUID compCid{};
            bool foundComp = false;
            for (Steinberg::int32 i = 0; i < nClasses; ++i) {
                Steinberg::PClassInfo ci{};
                if (factory->getClassInfo(i, &ci) == Steinberg::kResultOk
                    && std::strcmp(ci.category, "Audio Module Class") == 0) {
                    std::memcpy(compCid, ci.cid, sizeof(compCid));
                    foundComp = true;
                    break;
                }
            }
            Steinberg::Vst::IComponent* comp = nullptr;
            if (foundComp && factory->createInstance(compCid, Steinberg::Vst::IComponent::iid, (void**)&comp) == Steinberg::kResultOk && comp) {
                comp->initialize(nullptr);
                Steinberg::TUID ctrlCid{};
                Steinberg::Vst::IEditController* ctrl = nullptr;
                if (comp->getControllerClassId(ctrlCid) == Steinberg::kResultOk
                    && factory->createInstance(ctrlCid, Steinberg::Vst::IEditController::iid, (void**)&ctrl) == Steinberg::kResultOk && ctrl) {
                    ctrl->initialize(nullptr);
                    Steinberg::Vst::IConnectionPoint* cpComp = nullptr;
                    Steinberg::Vst::IConnectionPoint* cpCtrl = nullptr;
                    comp->queryInterface(Steinberg::Vst::IConnectionPoint::iid, (void**)&cpComp);
                    ctrl->queryInterface(Steinberg::Vst::IConnectionPoint::iid, (void**)&cpCtrl);
                    if (cpComp && cpCtrl) {
                        cpComp->connect(cpCtrl);
                        cpCtrl->connect(cpComp);
                    }
                    const Steinberg::int32 count = ctrl->getParameterCount();
                    outInfos.resize((size_t)std::max<Steinberg::int32>(0, count));
                    ok = count > 0;
                    for (Steinberg::int32 idx = 0; idx < count; ++idx) {
                        if (ctrl->getParameterInfo(idx, outInfos[(size_t)idx]) != Steinberg::kResultOk) {
                            ok = false;
                            break;
                        }
                    }
                    if (cpCtrl && cpComp) {
                        cpCtrl->disconnect(cpComp);
                        cpComp->disconnect(cpCtrl);
                    }
                    if (cpCtrl) cpCtrl->release();
                    if (cpComp) cpComp->release();
                    ctrl->terminate();
                    ctrl->release();
                }
                comp->terminate();
                comp->release();
            }
            factory->release();
        }
    }
    FreeLibrary(mod);
    return ok;
}

static juce::String vstTitle(const Steinberg::Vst::ParameterInfo& info) {
    return juce::String(juce::CharPointer_UTF16(reinterpret_cast<const juce::CharPointer_UTF16::CharType*>(info.title)));
}

// R080-E1: wait until a hosted instance is settled instead of sleeping a fixed time. A new Verb Room builds its
// first room on a background thread and, when that load finishes, writes the scene's default source and listener
// positions into its parameters from that thread. JUCE's VST3 wrapper hands such changes to the host only as
// output parameter changes of the NEXT process() call, and a setState in between does not clear them: the first
// blocks after the state load return the stale defaults, the host syncs them into the edit controller and the
// restored values are replaced (seen as "Source 1 X 0.5 -> 0.5075", about 1 run in 40; see runIdleRestoreTest).
// Settled = the instance renders an impulse (its room is live, so the default write has happened) and every
// host-visible parameter value stays the same over three consecutive processed rounds (so those changes have been
// delivered). Returns false on timeout. The bound is generous: the room loads on a below-normal-priority worker,
// which normal-priority CPU load on the same cores can starve for minutes.
static bool settleHostedInstance(juce::AudioPluginInstance& p, int timeoutMs) {
    const double deadline = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
    const int channels = std::max(2, std::max(p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()));
    juce::AudioBuffer<float> b(channels, 256);
    juce::MidiBuffer m;
    const auto& prm = p.getParameters();
    std::vector<float> previous, current((size_t)prm.size());
    bool sounded = false;
    int stableRounds = 0;
    while (juce::Time::getMillisecondCounterHiRes() < deadline) {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        double energy = 0.0;
        for (int k = 0; k < 4; ++k) {
            b.clear();
            if (k == 0) b.setSample(0, 0, 1.0f);
            p.processBlock(b, m);
            for (int c = 0; c < b.getNumChannels(); ++c)
                for (int i = 0; i < b.getNumSamples(); ++i) energy += (double)b.getSample(c, i) * b.getSample(c, i);
        }
        sounded |= energy > 1e-12;
        if (!sounded) continue;
        for (int i = 0; i < prm.size(); ++i) current[(size_t)i] = prm[i]->getValue();
        stableRounds = current == previous ? stableRounds + 1 : 0;
        previous = current;
        if (stableRounds >= 3) {
            for (int k = 0; k < 4; ++k) { b.clear(); p.processBlock(b, m); }
            std::printf("  settled after %.0f ms\n", juce::Time::getMillisecondCounterHiRes() - (deadline - timeoutMs));
            return true;
        }
    }
    std::printf("  not settled within %d ms (room rendered: %s)\n", timeoutMs, sounded ? "yes" : "no");
    return false;
}

// One APVTS value ("PARAM id") from a hosted Verb Room state (outer JUCE VST3 host XML, base64 IComponent inside).
static juce::String stateParam(const juce::MemoryBlock& state, const char* id) {
    if (auto outer = juce::AudioProcessor::getXmlFromBinary(state.getData(), (int)state.getSize()))
        if (auto* ic = outer->getChildByName("IComponent")) {
            juce::MemoryBlock inner;
            if (inner.fromBase64Encoding(ic->getAllSubText()))
                if (auto xml = juce::AudioProcessor::getXmlFromBinary(inner.getData(), (int)inner.getSize()))
                    for (auto* el : xml->getChildWithTagNameIterator("PARAM"))
                        if (el->getStringAttribute("id") == id) return el->getStringAttribute("value");
        }
    return "?";
}

static int runC3aParamProbe(juce::AudioPluginInstance& inst, const juce::String& vst3Path, const juce::String& old062Path) {
    int passes = 0, fails = 0;
    auto ck = [&](bool ok, const char* msg) {
        if (ok) { ++passes; std::printf("PASS [C3a VST3]: %s\n", msg); }
        else { ++fails; std::printf("FAIL [C3a VST3]: %s\n", msg); }
    };

    const auto& params = inst.getParameters();
    std::printf("Hosted JUCE AudioPluginInstance::getParameters().size() = %d (expected %d)\n",
                params.size(), verbp::kVst3HostParamCount);
    ck(params.size() == verbp::kVst3HostParamCount, "hosted VST3 exposes exactly 304 parameters");

    std::vector<Steinberg::Vst::ParameterInfo> infos;
    const bool rawOk = queryAllRawVst3Parameters(vst3Path, infos);
    std::printf("Raw VST3 IEditController::getParameterCount() = %zu (expected %d)\n",
                infos.size(), verbp::kVst3HostParamCount);
    ck(rawOk && (int)infos.size() == verbp::kVst3HostParamCount, "raw VST3 IEditController reports exactly 304 parameters");

    const int probeIndices[] = {
        0, verbp::kParamIndexMakeup, verbp::kParamIndexFirstPath, verbp::kParamIndexLastPath,
        verbp::kModOutParamFirstIndex, verbp::kModOutParamLastIndex,
        verbp::kSceneStateParamFirstIndex, verbp::kSceneStateParamFirstIndex + 1,
        verbp::kSceneStateParamFirstIndex + 2, verbp::kSceneStateParamLastIndex,
        verbp::kVst3BypassParamIndex
    };
    for (int idx : probeIndices) {
        if (idx < (int)infos.size()) {
            const auto& info = infos[(size_t)idx];
            const auto title = vstTitle(info);
            std::printf("  raw[%3d] id=0x%08x title=\"%s\" stepCount=%d default=%.3f flags=0x%x (auto=%d ro=%d hidden=%d bypass=%d)\n",
                        idx, (unsigned)info.id, title.toRawUTF8(), (int)info.stepCount, info.defaultNormalizedValue,
                        (unsigned)info.flags,
                        (int)((info.flags & Steinberg::Vst::ParameterInfo::kCanAutomate) != 0),
                        (int)((info.flags & Steinberg::Vst::ParameterInfo::kIsReadOnly) != 0),
                        (int)((info.flags & Steinberg::Vst::ParameterInfo::kIsHidden) != 0),
                        (int)((info.flags & Steinberg::Vst::ParameterInfo::kIsBypass) != 0));
        }
    }

    if ((int)infos.size() == verbp::kVst3HostParamCount) {
        bool stOk = true;
        for (int s = 0; s < verbp::kSceneStateParamCount; ++s) {
            const int idx = verbp::kSceneStateParamFirstIndex + s;
            const auto& info = infos[(size_t)idx];
            const bool canAuto = (info.flags & Steinberg::Vst::ParameterInfo::kCanAutomate) != 0;
            const bool isBypass = (info.flags & Steinberg::Vst::ParameterInfo::kIsBypass) != 0;
            const bool isRo = (info.flags & Steinberg::Vst::ParameterInfo::kIsReadOnly) != 0;
            const bool isHidden = (info.flags & Steinberg::Vst::ParameterInfo::kIsHidden) != 0;
            stOk &= (vstTitle(info) == "Scene State " + juce::String(s + 1))
                 && info.stepCount == 0
                 && std::abs(info.defaultNormalizedValue) < 1e-6
                 && canAuto && !isBypass && !isRo && !isHidden;
        }
        ck(stOk, "raw VST3 indices 299..302 are Scene State 1..4 (automatable, continuous, default 0.0, not Bypass)");

        const auto& byp = infos[(size_t)verbp::kVst3BypassParamIndex];
        ck(vstTitle(byp) == "Bypass" && (byp.flags & Steinberg::Vst::ParameterInfo::kIsBypass) != 0
           && (byp.flags & Steinberg::Vst::ParameterInfo::kCanAutomate) != 0,
           "raw VST3 index 303 is Bypass with kIsBypass | kCanAutomate");

        auto* hostBypass = inst.getBypassParameter();
        ck(hostBypass != nullptr && hostBypass == params[verbp::kVst3BypassParamIndex],
           "JUCE AudioPluginInstance::getBypassParameter() points to index 303");

        if (old062Path.isNotEmpty()) {
            // Both instances must have finished their first room load (and reported its defaults to the host)
            // before values are snapshotted or a state is exchanged; see settleHostedInstance.
            // Reproduction switches (not used by the release checks): VERB_C3A_HOLD_MS=<ms> idles the message loop
            // that long without processing audio first (a host that restores a project later), VERB_C3A_NO_SETTLE=1
            // skips the settling, as before R080-E1. Together they make the stale default echo deterministic.
            const int holdMs = juce::SystemStats::getEnvironmentVariable("VERB_C3A_HOLD_MS", "0").getIntValue();
            const bool settle = juce::SystemStats::getEnvironmentVariable("VERB_C3A_NO_SETTLE", "0") != "1";
            if (holdMs > 0) {
                std::printf("  repro: idling %d ms without processing; settling %s\n", holdMs, settle ? "on" : "OFF");
                juce::MessageManager::getInstance()->runDispatchLoopUntil(holdMs);
            }
            if (settle)
                ck(settleHostedInstance(inst, 300000), "new VST3 finishes its first room load and its own parameter writes reach the host");
            std::vector<Steinberg::Vst::ParameterInfo> oldInfos;
            const bool oldRawOk = queryAllRawVst3Parameters(old062Path, oldInfos);
            constexpr int kOldHostCount = verbp::kApvtsParamCount + verbp::kModOutParamCount + 1;
            constexpr int kOldBypassIdx = verbp::kApvtsParamCount + verbp::kModOutParamCount;
            ck(oldRawOk && (int)oldInfos.size() == kOldHostCount, "0.6.2 reference VST3 has 300 parameters");
            if ((int)oldInfos.size() == kOldHostCount) {
                bool prefixSame = true;
                for (int i = 0; i < kOldBypassIdx; ++i) {
                    if (oldInfos[(size_t)i].id != infos[(size_t)i].id || vstTitle(oldInfos[(size_t)i]) != vstTitle(infos[(size_t)i])) {
                        std::printf("  MISMATCH at index %d: old(0x%08x \"%s\") vs new(0x%08x \"%s\")\n",
                                    i, (unsigned)oldInfos[(size_t)i].id, vstTitle(oldInfos[(size_t)i]).toRawUTF8(),
                                    (unsigned)infos[(size_t)i].id, vstTitle(infos[(size_t)i]).toRawUTF8());
                        prefixSame = false;
                        break;
                    }
                }
                ck(prefixSame, "all 299 existing parameter slots (0..282 APVTS + 283..298 Mod Out) preserve identical VST3 ParamID and title vs 0.6.2");
                const auto oldBypassId = oldInfos[(size_t)kOldBypassIdx].id;
                const auto newBypassId = infos[(size_t)verbp::kVst3BypassParamIndex].id;
                std::printf("  Bypass ParamID: 0.6.2[299]=0x%08x  new[303]=0x%08x (equal=%d)\n",
                            (unsigned)oldBypassId, (unsigned)newBypassId, (int)(oldBypassId == newBypassId));
                ck(oldBypassId == newBypassId, "VST3 Bypass ParamID is unchanged between 0.6.2 (index 299) and new build (index 303)");
            }

            // Cross-version state + non-zero Bypass test through hosted VST3 instances (0.6.2 <-> new)
            juce::AudioPluginFormatManager fm2;
            fm2.addFormat(new juce::VST3PluginFormat());
            juce::OwnedArray<juce::PluginDescription> oldDescs;
            juce::VST3PluginFormat oldFmt;
            oldFmt.findAllTypesForFile(oldDescs, juce::File(old062Path).getFullPathName());
            juce::String oldErr;
            auto oldInst = oldDescs.isEmpty() ? nullptr : fm2.createPluginInstance(*oldDescs[0], 48000.0, 256, oldErr);
            ck(oldInst != nullptr, "0.6.2 reference VST3 instantiates cleanly via JUCE VST3PluginFormat");
            if (oldInst) {
                oldInst->prepareToPlay(48000.0, 256);
                if (holdMs > 0) juce::MessageManager::getInstance()->runDispatchLoopUntil(holdMs);
                if (settle)
                    ck(settleHostedInstance(*oldInst, 300000), "0.6.2 reference VST3 finishes its first room load and its own parameter writes reach the host");
                const auto& oldParams = oldInst->getParameters();
                // Set distinct APVTS values + non-zero Bypass on 0.6.2 (at old index 299)
                auto findByName = [](const juce::Array<juce::AudioProcessorParameter*>& list, const char* nm) -> juce::AudioProcessorParameter* {
                    for (auto* prm : list) if (prm && prm->getName(64) == nm) return prm;
                    return nullptr;
                };
                if (auto* pGain = findByName(oldParams, "Output Gain")) pGain->setValueNotifyingHost(0.625f);
                if (auto* pMix = findByName(oldParams, "Dry/Wet Mix")) pMix->setValueNotifyingHost(0.42f);
                if (auto* pMode = findByName(oldParams, "Mode")) pMode->setValueNotifyingHost(1.0f);
                auto* oldByp = oldInst->getBypassParameter();
                ck(oldByp != nullptr && oldByp == oldParams[kOldBypassIdx], "0.6.2 Bypass sits at index 299");
                if (oldByp) oldByp->setValueNotifyingHost(1.0f);

                juce::AudioBuffer<float> warm(2, 256);
                juce::MidiBuffer midi;
                for (int i = 0; i < 4; ++i) { warm.clear(); oldInst->processBlock(warm, midi); }
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);

                // Snapshot all 283 APVTS values + 16 Mod Out + Bypass from 0.6.2
                std::vector<float> oldVals((size_t)kOldHostCount, 0.f);
                for (int i = 0; i < kOldHostCount; ++i) oldVals[(size_t)i] = oldParams[i]->getValue();

                juce::MemoryBlock state062;
                oldInst->getStateInformation(state062);
                ck(state062.getSize() > 0, "0.6.2 VST3 exports state with non-zero Bypass");

                // Load 0.6.2 state into NEW 304-parameter VST3!
                // First dirty st1..st4 on new instance to prove old state resets them to 0.
                for (int s = 0; s < verbp::kSceneStateParamCount; ++s)
                    params[verbp::kSceneStateParamFirstIndex + s]->setValueNotifyingHost(0.25f * (float)(s + 1));
                if (hostBypass) hostBypass->setValueNotifyingHost(0.0f);

                if (holdMs > 0) {
                    juce::MemoryBlock pre;
                    inst.getStateInformation(pre);
                    std::printf("  trace: 0.6.2 state s1x=%s lx=%s (host %.5f); new before load s1x=%s (host %.5f)\n",
                                stateParam(state062, "s1x").toRawUTF8(), stateParam(state062, "lx").toRawUTF8(), oldVals[0],
                                stateParam(pre, "s1x").toRawUTF8(), params[0]->getValue());
                }
                inst.setStateInformation(state062.getData(), (int)state062.getSize());
                if (holdMs > 0) {
                    juce::MemoryBlock post;
                    inst.getStateInformation(post);
                    std::printf("  trace: right after setState plug-in s1x=%s host %.5f\n", stateParam(post, "s1x").toRawUTF8(), params[0]->getValue());
                }
                juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
                if (holdMs > 0) {
                    juce::MemoryBlock post;
                    inst.getStateInformation(post);
                    std::printf("  trace: after 100 ms message loop plug-in s1x=%s host %.5f\n", stateParam(post, "s1x").toRawUTF8(), params[0]->getValue());
                }
                for (int i = 0; i < 4; ++i) { warm.clear(); inst.processBlock(warm, midi); }

                bool apvtsMatch = true;
                for (int i = 0; i < verbp::kApvtsParamCount; ++i) {
                    const float got = params[i]->getValue();
                    if (std::abs(got - oldVals[(size_t)i]) > 1e-4f) {
                        std::printf("  APVTS diff at %d (%s): old=%.5f new=%.5f\n",
                                    i, params[i]->getName(64).toRawUTF8(), oldVals[(size_t)i], got);
                        apvtsMatch = false;
                        break;
                    }
                }
                if (!apvtsMatch || holdMs > 0) {
                    // Diagnostic: what the plug-in itself holds (its state), not only the host's parameter cache.
                    juce::MemoryBlock now;
                    inst.getStateInformation(now);
                    std::printf("  trace: after load+blocks plug-in s1x=%s lx=%s host s1x=%.5f\n", stateParam(now, "s1x").toRawUTF8(),
                                stateParam(now, "lx").toRawUTF8(), params[0]->getValue());
                }
                ck(apvtsMatch, "0.6.2 state loaded into new VST3 preserves all 283 APVTS values identically");

                bool moMatch = true;
                for (int s = 0; s < verbp::kModOutParamCount; ++s) {
                    const int idx = verbp::kModOutParamFirstIndex + s;
                    if (std::abs(params[idx]->getValue() - oldVals[(size_t)idx]) > 1e-4f) moMatch = false;
                }
                ck(moMatch, "0.6.2 state loaded into new VST3 preserves all 16 Mod Out values");

                bool stZero = true;
                for (int s = 0; s < verbp::kSceneStateParamCount; ++s) {
                    const float v = params[verbp::kSceneStateParamFirstIndex + s]->getValue();
                    if (std::abs(v) > 1e-6f) {
                        std::printf("  st%d after 0.6.2 load = %.5f (expected 0)\n", s + 1, v);
                        stZero = false;
                    }
                }
                ck(stZero, "0.6.2 state loaded into new VST3 resets st1..st4 to 0.0 (does not inherit old Bypass index 299)");

                const float newBypVal = hostBypass ? hostBypass->getValue() : -1.f;
                std::printf("  0.6.2 Bypass=1.0 -> new VST3 Bypass[303]=%.3f, st1[299]=%.3f\n",
                            newBypVal, params[verbp::kSceneStateParamFirstIndex]->getValue());
                ck(std::abs(newBypVal - 1.0f) < 1e-4f,
                   "0.6.2 state with Bypass=1.0 restores Bypass=1.0 via VST3 ParamID on new VST3 index 303");

                // Verify Bypass actually bypasses audio cleanly without crashing!
                warm.clear();
                warm.setSample(0, 0, 0.5f);
                warm.setSample(1, 0, -0.25f);
                inst.processBlock(warm, midi);
                ck(std::abs(warm.getSample(0, 0) - 0.5f) < 1e-5f && std::abs(warm.getSample(1, 0) - (-0.25f)) < 1e-5f,
                   "new VST3 honours restored Bypass=1.0 on processBlock without crashing");

                // Reverse compatibility: save NEW state (with non-zero st1..st4 + sceneState route) and load into 0.6.2 VST3!
                if (hostBypass) hostBypass->setValueNotifyingHost(0.0f);
                params[verbp::kSceneStateParamFirstIndex + 0]->setValueNotifyingHost(0.75f);
                params[verbp::kSceneStateParamFirstIndex + 1]->setValueNotifyingHost(0.35f);
                juce::MemoryBlock stateNew;
                inst.getStateInformation(stateNew);

                // Inject a sceneState modulation route into the IComponent inner XML as well
                if (auto outer = juce::AudioProcessor::getXmlFromBinary(stateNew.getData(), (int)stateNew.getSize())) {
                    if (auto* ic = outer->getChildByName("IComponent")) {
                        juce::MemoryBlock innerMb;
                        if (innerMb.fromBase64Encoding(ic->getAllSubText())) {
                            if (auto xml = juce::AudioProcessor::getXmlFromBinary(innerMb.getData(), (int)innerMb.getSize())) {
                                auto* modEl = xml->getChildByName("Modulation");
                                if (!modEl) { modEl = new juce::XmlElement("Modulation"); xml->addChildElement(modEl); }
                                auto* rtEl = new juce::XmlElement("Route");
                                rtEl->setAttribute("enabled", 1);
                                rtEl->setAttribute("object", 0);
                                rtEl->setAttribute("driver", "x");
                                rtEl->setAttribute("targetObject", -1);
                                rtEl->setAttribute("target", "sceneState");
                                rtEl->setAttribute("stateAxis", 1);
                                rtEl->setAttribute("attackMs", 10.0);
                                rtEl->setAttribute("releaseMs", 20.0);
                                auto* cvEl = new juce::XmlElement("Curve");
                                cvEl->setAttribute("inputMin", 0.0); cvEl->setAttribute("inputMax", 10.0);
                                cvEl->setAttribute("outputMin", -0.5); cvEl->setAttribute("outputMax", 0.5);
                                cvEl->setAttribute("invert", 0); cvEl->setAttribute("clamp", 1);
                                auto* n0 = new juce::XmlElement("Node"); n0->setAttribute("x", 0.0); n0->setAttribute("y", 0.0);
                                auto* n1 = new juce::XmlElement("Node"); n1->setAttribute("x", 1.0); n1->setAttribute("y", 1.0);
                                cvEl->addChildElement(n0); cvEl->addChildElement(n1);
                                rtEl->addChildElement(cvEl);
                                modEl->addChildElement(rtEl);
                                juce::MemoryBlock patchedInner;
                                juce::AudioProcessor::copyXmlToBinary(*xml, patchedInner);
                                ic->deleteAllTextElements();
                                ic->addTextElement(patchedInner.toBase64Encoding());
                                juce::MemoryBlock patchedOuter;
                                juce::AudioProcessor::copyXmlToBinary(*outer, patchedOuter);
                                stateNew = patchedOuter;
                            }
                        }
                    }
                }

                oldInst->setStateInformation(stateNew.getData(), (int)stateNew.getSize());
                juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
                bool oldFinite = true;
                for (int i = 0; i < 8; ++i) {
                    warm.clear();
                    if (i == 0) warm.setSample(0, 0, 0.25f);
                    oldInst->processBlock(warm, midi);
                    for (int ch = 0; ch < 2; ++ch)
                        for (int s = 0; s < 256; ++s)
                            oldFinite &= std::isfinite(warm.getSample(ch, s));
                }
                const float oldGainAfter = findByName(oldParams, "Output Gain") ? findByName(oldParams, "Output Gain")->getValue() : -1.f;
                ck(oldFinite && std::abs(oldGainAfter - 0.625f) < 1e-4f,
                   "0.6.2 reference VST3 loads new state (with SceneStateValues + sceneState route) without crashing and preserves APVTS");
                oldInst.reset();
            }
        }
    }

    std::printf("FINAL C3a VST3 probe: %d pass, %d fail\n", passes, fails);
    return fails ? 1 : 0;
}

// R080-E1 reproduction, not one of the release smoke modes: a host restores a project some time after creating the
// plug-in, without processing audio in between (VERB_C3A_HOLD_MS in c3a-probe shows the same). Verb Room's first room
// load writes the scene's default source and listener positions into its parameters from its background thread;
// JUCE's VST3 wrapper reports such writes to the host only as output parameter changes of the next process() call,
// and a setState in between does not clear them. The first processed block after the state load then returns the old
// defaults, the host syncs them into the edit controller as the VST3 protocol requires, and the restored position is
// replaced by the room default. Exit 0 = the restored value survives; 1 = it is overwritten (the issue is present).
// R080-D4 options: pumpIdle = false sleeps instead of dispatching messages while idle (a host busy loading a project: the
// plug-in's posted writes wait in the message queue until after the restore); states > 1 restores that many states in a row
// (Source 1 X = 1.25, 1.75, 2.25 ...), the last one must survive.
static int runIdleRestoreTest(juce::AudioPluginInstance& inst, int idleMs, bool pumpIdle = true, int states = 1) {
    if (pumpIdle) juce::MessageManager::getInstance()->runDispatchLoopUntil(idleMs);  // first room load finishes, no processing
    else juce::Thread::sleep(idleMs);
    juce::MemoryBlock own;
    inst.getStateInformation(own);
    const juce::String atIdle = stateParam(own, "s1x");
    bool patched = false;
    auto withS1x = [&](double x) {  // the same state with Source 1 X = x m, as a saved project would carry it
        juce::MemoryBlock saved = own;
        bool found = false;
        if (auto outer = juce::AudioProcessor::getXmlFromBinary(own.getData(), (int)own.getSize()))
            if (auto* ic = outer->getChildByName("IComponent")) {
                juce::MemoryBlock inner;
                if (inner.fromBase64Encoding(ic->getAllSubText()))
                    if (auto xml = juce::AudioProcessor::getXmlFromBinary(inner.getData(), (int)inner.getSize())) {
                        for (auto* el : xml->getChildWithTagNameIterator("PARAM"))
                            if (el->getStringAttribute("id") == "s1x") { el->setAttribute("value", x); found = true; }
                        juce::MemoryBlock innerOut;
                        juce::AudioProcessor::copyXmlToBinary(*xml, innerOut);
                        ic->deleteAllTextElements();
                        ic->addTextElement(innerOut.toBase64Encoding());
                        saved.reset();
                        juce::AudioProcessor::copyXmlToBinary(*outer, saved);
                    }
            }
        patched = found;
        return saved;
    };
    states = std::max(1, states);
    double expected = 1.25;
    for (int i = 0; i < states; ++i) {
        expected = 1.25 + 0.5 * i;
        const auto saved = withS1x(expected);
        inst.setStateInformation(saved.getData(), (int)saved.getSize());
    }
    juce::MemoryBlock check;
    inst.getStateInformation(check);
    const juce::String afterLoad = stateParam(check, "s1x");
    juce::AudioBuffer<float> b(std::max(2, inst.getTotalNumOutputChannels()), 256);
    juce::MidiBuffer m;
    for (int i = 0; i < 8; ++i) { b.clear(); inst.processBlock(b, m); }
    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    for (int i = 0; i < 8; ++i) { b.clear(); inst.processBlock(b, m); }
    inst.getStateInformation(check);
    const juce::String afterBlocks = stateParam(check, "s1x");
    const bool ok = patched && std::abs(afterBlocks.getDoubleValue() - expected) < 1e-3;
    std::printf("idle-restore: idle %d ms (%s), %d state(s), Source 1 X at idle=%s, saved=%.2f, after setState=%s, after 16 blocks=%s (host %.5f)\n",
                idleMs, pumpIdle ? "messages dispatched" : "sleeping", states, atIdle.toRawUTF8(), expected, afterLoad.toRawUTF8(),
                afterBlocks.toRawUTF8(), inst.getParameters()[0]->getValue());
    std::printf("%s: a state restored after an idle period %s the first processed blocks\n",
                ok ? "PASS" : "FAIL", ok ? "survives" : "is overwritten by the room defaults in");
    return ok ? 0 : 1;
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String path = argc > 1 ? argv[1] : "build-msvc/plugin/VerbPlugin_artefacts/Release/VST3/Verb Room.vst3";
    const juce::String mode = argc > 2 ? argv[2] : "web";
    SetEnvironmentVariableA("VERB_UI", mode.toRawUTF8());

    juce::AudioPluginFormatManager fm;
    fm.addFormat(new juce::VST3PluginFormat());
    juce::OwnedArray<juce::PluginDescription> descs;
    juce::VST3PluginFormat vst3;
    vst3.findAllTypesForFile(descs, juce::File(path).getFullPathName());
    if (descs.isEmpty()) { std::printf("FAIL: no plugin description found in %s\n", path.toRawUTF8()); return 2; }
    juce::String err;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    auto inst = fm.createPluginInstance(*descs[0], 48000.0, 256, err);
    if (inst == nullptr) { std::printf("FAIL: cannot instantiate: %s\n", err.toRawUTF8()); return 2; }
    std::printf("loaded %s in %d ms (UI mode requested: %s)\n", inst->getName().toRawUTF8(), (int)(juce::Time::getMillisecondCounterHiRes() - t0), mode.toRawUTF8());
    inst->prepareToPlay(48000.0, 256);

    if (mode == "c3a-probe") {
        const int rc = runC3aParamProbe(*inst, path, argc > 3 ? juce::String(argv[3]) : juce::String());
        inst.reset();
        return rc;
    }
    if (mode == "g8-host") {
        const int rc = runG8HostTest(*inst, path);
        inst.reset();
        return rc;
    }
    if (mode == "midi-bus") {
        const int rc = runMidiBusTest(*inst, argc > 3 ? juce::String(argv[3]) : juce::String(), !(argc > 4 && juce::String(argv[4]) == "expect-none"));
        inst.reset();
        return rc;
    }
    if (mode == "idle-restore") {
        bool pumpIdle = true;
        int states = 1;
        for (int a = 4; a < argc; ++a) {  // idle-restore [idleMs] [sleep] [states=N]
            const juce::String opt(argv[a]);
            if (opt == "sleep") pumpIdle = false;
            else if (opt.startsWith("states=")) states = opt.fromFirstOccurrenceOf("=", false, false).getIntValue();
        }
        const int rc = runIdleRestoreTest(*inst, argc > 3 ? juce::String(argv[3]).getIntValue() : 1500, pumpIdle, states);
        inst.reset();
        return rc;
    }
    if (mode == "wide-host") {
        const int rc = runWideHostTest(*inst, path);
        inst.reset();
        return rc;
    }

    std::unique_ptr<juce::AudioProcessorEditor> ed(inst->createEditorIfNeeded());
    if (ed == nullptr) { std::printf("FAIL: no editor\n"); return 2; }
    std::printf("editor size %dx%d\n", ed->getWidth(), ed->getHeight());
    ed->setTopLeftPosition(40, 40);
    ed->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    ed->setVisible(true);

    const double t1 = juce::Time::getMillisecondCounterHiRes();
    bool seen = false, shellSeen = false;
    double bgFrac = 0, vpFrac = 0, accent = 0;
    while (juce::Time::getMillisecondCounterHiRes() - t1 < 20000) {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(250);
        const HWND hwnd = (HWND)ed->getWindowHandle();
        shellSeen = hasLoadedWebShell(hwnd);
        Shot s;
        if (!grab(hwnd, s)) continue;
        size_t bg = 0, vp = 0, ac = 0, n = (size_t)s.w * s.h;
        for (size_t i = 0; i < n; ++i) {
            const unsigned char* p = &s.bgra[i * 4];
            const bool isVp = closeTo(p, 0x10, 0x0e, 0x0b, 6) || closeTo(p, 0x14, 0x13, 0x13, 5);
            const bool isChrome = closeTo(p, 0x0b, 0x10, 0x13, 8) || closeTo(p, 0x15, 0x1d, 0x22, 10) || closeTo(p, 0x18, 0x22, 0x27, 10);
            if (isVp) ++vp;
            if (isVp || isChrome) ++bg;
            if (closeTo(p, 0x15, 0xd5, 0xa5, 20) || closeTo(p, 0x2f, 0xd1, 0xa8, 20) || closeTo(p, 0x27, 0xb0, 0x8f, 20)) ++ac;
        }
        bgFrac = (double)bg / (double)n;
        vpFrac = (double)vp / (double)n;
        accent = (double)ac;
        if (shellSeen && bgFrac > 0.55 && vpFrac >= 0.08 && ac >= 60) { seen = true; break; }
    }
    const int ms = (int)(juce::Time::getMillisecondCounterHiRes() - t1);
    std::printf("window pixels: page background %.1f %% (viewport %.1f %%), accent-coloured pixels %d, webview %s (after %d ms)\n",
        bgFrac * 100.0, vpFrac * 100.0, (int)accent, shellSeen ? "loaded" : "absent", ms);
    std::printf("%s: the editor window %s the production web-ui look\n",
        seen ? "WEB-SHELL-SEEN" : "WEB-SHELL-NOT-SEEN", seen ? "shows" : "does not show");

    ed.reset();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
    inst.reset();
    return seen == (mode == "web") ? 0 : 1;
}
