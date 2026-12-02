// Short focused T8 regression. No audio/stress suite.
static int runT8ReviewTest(VerbProcessor& p) {
    juce::Array<juce::var> events;
    EditorBridge bridge(p,[&](const juce::String& name,const juce::var& m){if(name=="verb.message")events.add(prop(m,"payload"));});
    bridge.handle(obj({{"schemaVersion",1},{"sessionId","t8"},{"kind","hello"},{"payload",obj({{"supportedVersions",array({1})},{"ready",true}})}}));
    bridge.handle(obj({{"schemaVersion",1},{"sessionId","t8"},{"kind","command"},{"requestId","subscribe"},{"baseRevision",decimal(p.getRevision())},{"payload",obj({{"op","telemetry.subscribe"},{"topics",array({"status"})}})}}));
    check(p.editScene([](verb::Scene& s){s.clutter.count=18;s.clutter.seed=103;s.clutter.minDist=1.1;}),"T8 clutter edit accepted");
    const auto start=juce::Time::getMillisecondCounterHiRes();const auto early=bridge.clutterObjects();
    const double ms=juce::Time::getMillisecondCounterHiRes()-start;
    check((bool)prop(early,"preview")&&!(bool)prop(early,"stale"),"T8 deterministic placement published before acoustic rebuild");
    const auto until=start+10000;
    while(!p.isWebSceneCurrent()&&juce::Time::getMillisecondCounterHiRes()<until)juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
    const auto applied=bridge.clutterObjects();
    check(p.isWebSceneCurrent()&&!(bool)prop(applied,"preview")&&juce::JSON::toString(prop(early,"objects"))==juce::JSON::toString(prop(applied,"objects")),"T8 early placement equals rebuilt engine exactly (seed, minDist, geometry)");
    check(prop(early,"objects").size()>0&&prop(early,"objects").size()<=18&&ms<100,"T8 populated early placement within 100 ms and wall budget");
    std::string why;
    check(schemas.validate(schemas.files["event.schema.json"],early,"event.schema.json",why,"$"),"T8 additive preview event validates");
    const auto set=[&](const char* id,double v){auto* q=p.apvts.getParameter(id);q->setValueNotifyingHost(q->convertTo0to1((float)v));};
    set("mode",1);set("decayLow",1.7);
    check(!p.isWebTailCurrent(),"T8 requested decay mismatch immediately invalidates applied tail");
    bridge.tick(true,10000);bridge.tick(true,10100);bridge.tick(true,10160);
    bool delayed=false,shown=false,valid=true;
    for(const auto& e:events)if(prop(e,"event").toString()=="status.load"){
        delayed|=!(bool)prop(e,"rebuilding");shown|=(bool)prop(e,"rebuilding");
        valid&=schemas.validate(schemas.files["event.schema.json"],e,"event.schema.json",why,"$");
    }
    check(delayed&&shown&&valid,"T8 real rebuild indication delayed by 150 ms with valid status events");

    {
        const auto rooms=verbp::builtinRooms();
        const auto livingIt=std::find_if(rooms.begin(),rooms.end(),[](const auto& r){return r.name=="Living room";});
        check(livingIt!=rooms.end(),"T8 finds Living room built-in preset");
        if(livingIt!=rooms.end()) {
            const auto prevLoad=p.getLoadSerial();
            p.loadSceneText(livingIt->text,livingIt->name,true);
            const auto loadDeadline=juce::Time::getMillisecondCounterHiRes()+15000.0;
            while(juce::Time::getMillisecondCounterHiRes()<loadDeadline) {
                juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
                if(p.getLoadSerial()!=prevLoad && p.getLoadState()==2 && !p.isRoomLoadPending() && p.isWebSceneCurrent()) break;
                juce::Thread::sleep(2);
            }
            check(p.getLoadState()==2 && !p.isRoomLoadPending() && p.isWebSceneCurrent(),"T8 Living room finishes initial load");
            const auto modeledBefore=p.getWebModeledScene();
            const auto initialClutter=bridge.clutterObjects();
            check((int)prop(initialClutter,"requested")==14 && prop(initialClutter,"objects").size()==14,"T8 Living room initial clutter count and objects == 14");

            const int ch=std::max(2,std::max(p.getTotalNumInputChannels(),p.getTotalNumOutputChannels()));
            juce::AudioBuffer<float> buf(ch,128);
            juce::MidiBuffer midi;
            const auto settleStart=juce::Time::getMillisecondCounterHiRes();
            const auto settleDeadline=settleStart+15000.0;
            double tickNow=std::max(10250.0,settleStart);
            int blocks=0;
            while(juce::Time::getMillisecondCounterHiRes()<settleDeadline) {
                buf.clear();
                p.processBlock(buf,midi);
                ++blocks;
                tickNow=std::max(tickNow+16.0,juce::Time::getMillisecondCounterHiRes());
                bridge.tick(true,tickNow);
                juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
                const double elapsedMs=juce::Time::getMillisecondCounterHiRes()-settleStart;
                if(blocks>=240 && elapsedMs>=700.0 && p.isTailCurrent() && p.isWebSceneCurrent()) break;
                juce::Thread::sleep(2);
            }
            const auto settledClutter=bridge.clutterObjects();
            const auto modeledAfter=p.getWebModeledScene();
            check(p.isTailCurrent() && p.isWebSceneCurrent(),"T8 Living room tail and scene settled after audio blocks");
            check(modeledBefore && modeledAfter && modeledAfter != modeledBefore,"T8 Living room publishTailLength updated webModeledScene");
            check((int)prop(settledClutter,"requested")==14 && prop(settledClutter,"objects").size()==14,"T8 Living room clutter remains visible after publishTailLength settle");
            check(juce::JSON::toString(prop(settledClutter,"objects"))==juce::JSON::toString(prop(initialClutter,"objects")),"T8 Living room settled clutter geometry matches initial load");
            check(modeledAfter && modeledAfter->clutter.count==14,"T8 getWebModeledScene preserves clutter.count == 14");
        }
    }

    std::printf("T8 placement %.3f ms, %d objects; %d pass, %d fail\n",ms,prop(early,"objects").size(),passes,fails);
    return fails?1:0;
}
