void Desk::showJson(const J& j) {
    jsonView=true;selectedPayload=j;
    auto value=wide(j.dump(2));
    for(size_t i=0;(i=value.find(L'\n',i))!=std::wstring::npos;i+=2)value.insert(i,1,L'\r');
    SetWindowTextW(output,value.c_str());SendMessageW(output,EM_SETSEL,0,0);
    layout();SetFocus(output);invalidate();
}
void Desk::restoreTerminal() {
    jsonView=false;selectedPayload=obj();SetWindowTextW(output,history.c_str());
    SendMessageW(output,EM_SETSEL,history.size(),history.size());SendMessageW(output,EM_SCROLLCARET,0,0);
    layout();SetFocus(input);invalidate();
}
#include "piano.inc"
#include "rack.inc"
