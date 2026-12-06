std::wstring Desk::snapLabel()const {
    if(!snapEnabled)return tr(L"Snap off",L"スナップなし");
    constexpr std::array names{L"1/4",L"1/8",L"1/8T",L"1/16",L"1/16T",L"1/32"};
    auto grid=std::find(SnapGrids.begin(),SnapGrids.end(),snapGrid);
    return tr(L"Snap ",L"グリッド ")+std::wstring(grid==SnapGrids.end()?L"1/16":names[grid-SnapGrids.begin()]);
}
void Desk::snapMenu() {
    HMENU menu=CreatePopupMenu();
    constexpr std::array names{L"1/4",L"1/8",L"1/8T",L"1/16",L"1/16T",L"1/32"};
    AppendMenuW(menu,MF_STRING|(snapEnabled?0:MF_CHECKED),1,tr(L"Off",L"オフ").c_str());
    for(size_t i=0;i<names.size();++i)
        AppendMenuW(menu,MF_STRING|(snapEnabled&&snapGrid==SnapGrids[i]?MF_CHECKED:0),UINT_PTR(i+2),names[i]);
    POINT p{};GetCursorPos(&p);
    int selected=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,p.x,p.y,0,h,nullptr);
    DestroyMenu(menu);
    if(selected==1)run("settings_set",{{"snapEnabled",false}});
    else if(selected>=2)run("settings_set",{{"snapEnabled",true},{"snapGrid",SnapGrids[selected-2]}});
}
Tick Desk::snapTime(Tick tick)const {
    if(!ready||!snapEnabled||(GetKeyState(VK_MENU)&0x8000))return tick;
    Clock clock(project);tick=std::clamp(tick,Tick(0),MaxTick);
    auto bar=clock.barAt(tick);
    return std::min(nearestGrid(tick,clock.bar(bar),snapGrid),clock.bar(bar+1));
}
void Desk::showShortcuts() {
    auto keys=tr(
        L"Space  Play / Stop\nHome / End  Start / End of arrangement\n[ / ]  Previous / next bar\n"
        L"M / S  Mute / Solo selected track\nG  Toggle snap\nAlt + drag  Bypass snap while dragging\n"
        L"Q  Quantize selected clip to the chosen grid\nCtrl+D  Duplicate selected clip\n"
        L"Ctrl+Z / Ctrl+Shift+Z  Undo / Redo\nCtrl+O / Ctrl+S  Open / Save\nCtrl+Shift+S  Save As\nCtrl+Tab  Switch Studio and CLI",
        L"Space  再生／停止\nHome／End  曲頭／曲末\n[／]  前／次の小節\n"
        L"M／S  選択トラックのミュート／ソロ\nG  スナップ切り替え\nAlt＋ドラッグ  一時的にスナップ解除\n"
        L"Q  選択クリップを設定グリッドでクオンタイズ\nCtrl+D  選択クリップを複製\n"
        L"Ctrl+Z／Ctrl+Shift+Z  元に戻す／やり直す\nCtrl+O／Ctrl+S  開く／保存\nCtrl+Shift+S  名前を付けて保存\nCtrl+Tab  Studio／CLI切り替え");
    MessageBoxW(h,keys.c_str(),tr(L"TBDA keyboard shortcuts",L"TBDA キーボードショートカット").c_str(),MB_OK);
}
