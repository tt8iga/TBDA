namespace {
size_t frameAt(const Clock& c,Tick tick){return size_t(std::llround(c.seconds(tick)*Rate));}
}
void Engine::cancelPreview() {
    ++playRequest;previewPending=false;
    if(previewCancelled)previewCancelled->store(true);
    std::scoped_lock guard(previewMutex);previewQueue.reset();
}
void Engine::queuePreview() {
    cancelPreview();
    previewError.clear();previewPending=true;
    previewCancelled=std::make_shared<std::atomic_bool>(false);
    {
        std::scoped_lock guard(previewMutex);previewQueue=PreviewRequest{project,playRequest,previewCancelled};
    }
    previewWake.notify_one();
}
void Engine::updatePlayback(bool liveMix) {
    player.gains(playbackGains(project));
    if(liveMix)return;
    if(endTick(project)>0&&(playback||previewPending||flag(player.report(),"playing")))queuePreview();
    else if(endTick(project)==0){cancelPreview();playback.reset();player.offer({});player.stop();}
}
void Engine::previewLoop(std::stop_token stop) {
    while(!stop.stop_requested()) {
        PreviewRequest job;
        {
            std::unique_lock lock(previewMutex);
            previewWake.wait(lock,[&]{return stop.stop_requested()||previewQueue.has_value();});
            if(stop.stop_requested())return;
            job=std::move(*previewQueue);previewQueue.reset();
        }
        try {
            auto ready=std::make_shared<RealtimeGraph>(job.session,job.cancelled.get());
            std::scoped_lock guard(stateMutex);
            if(job.generation!=playRequest||job.cancelled->load())continue;
            playback=std::move(ready);previewPending=false;
            player.gains(playbackGains(project));player.offer(playback);
        } catch(const std::exception& e) {
            std::scoped_lock guard(stateMutex);
            if(job.generation!=playRequest||job.cancelled->load())continue;
            previewPending=false;previewError=e.what();
            if(!playback)player.stop();
            else player.offer(playback);
        }
    }
}
J Engine::transport(std::string_view n,const J& a,std::unique_lock<std::mutex>&) {
    Clock clock(project);auto current=player.report();
    bool was=flag(current,"playing");
    if(was)cursor=std::min(endTick(project),clock.tick(current["seconds"]));
    if(n=="transport_stop"){player.stop();return status(false)["transport"];}
    Tick end=endTick(project);
    if(n=="transport_seek"||a.contains("tick")||a.contains("bar"))cursor=std::min(pos(project,a),end);
    else if(cursor>=end)cursor=0;
    if(n=="transport_seek"&&!was) {
        player.seek(frameAt(clock,cursor));return status(false)["transport"];
    }
    if(n=="transport_seek"&&cursor>=end){player.stop();player.seek(frameAt(clock,cursor));return status(false)["transport"];}
    require(end>0&&cursor<end,"Arrange clips before playback");
    auto start=frameAt(clock,cursor);
    if(!playback&&!previewPending)queuePreview();
    if(!was&&previewPending)player.offer({});
    player.gains(playbackGains(project));
    if(was)player.seek(start);else player.play(start);
    return status(false)["transport"];
}
