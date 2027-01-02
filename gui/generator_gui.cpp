#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include "english.h"
#include "gui_urls.h"
#include "self_test_wait.h"
#include <commctrl.h>
#include <iostream>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <thread>
#include <mutex>
#include <deque>
#include <memory>
#include <iomanip>
#include <windowsx.h>

using namespace juraic_gui;
namespace {
constexpr UINT PUMP=WM_APP+1;
enum Id {
    START = 100,
    CANCEL,
    LOAD_CONFIG,
    SAVE_CONFIG,
    DEFAULTS,
    RESULTS = 120,
    LOAD_RESULT,
    COPY_URL,
    OPEN_URL,
    PREV,
    NEXT,
    PLAY,
    IGNITE,
    LAST,
    SLIDER,
    SPEED,
    FOLDER,
    OPEN_FOLDER,
    DETAIL,
    STATE,
    COUNT,
    PROGRESS,
    FRAME_LABEL,
    OUTPUT_BASE,
    OUTPUT_RUN,
    CAPACITY,
    URL_FORMAT,
    EXPORT_URLS,
    EDIT_MODE,
    NEW_BOARD,
    LOAD_BOARD,
    SAVE_BOARD,
    CLONE_BOARD,
    UNDO,
    REDO,
    EDIT_HELP,
    FIELD_SIZE,
    FIELD_LABEL,
    LANGUAGE_LABEL,
    LANGUAGE
};
constexpr int PIECE_FIRST=400; // the buttons of the palette: PIECE_FIRST + the kind (gui_editor.h, Piece)
constexpr Caption paletteLabels[] = {L"消す",     L"赤",   L"緑",   L"青", L"黄", L"紫",
                                     L"おじゃま", L"得点", L"かた", L"鉄", L"壁"};
struct Event { enum Kind { Saved, Done } kind; Record record; int code=0; std::string error; };
std::wstring wide(const std::string& s) {
    if(s.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),nullptr,0);
    std::wstring w(n,L'\0'); MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),w.data(),n); return w;
}
std::string utf8(const std::wstring& s) {
    if(s.empty()) return {};
    int n=WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    std::string v(n,'\0'); WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),v.data(),n,nullptr,nullptr); return v;
}
std::wstring text(HWND w) {int n=GetWindowTextLengthW(w); std::wstring v(n+1,L'\0'); GetWindowTextW(w,v.data(),n+1); v.resize(n);return v;}
class App {
public:
    HWND window=nullptr, board=nullptr;
    HFONT font=nullptr, titleFont=nullptr, pieceFont=nullptr;
    HBRUSH background=CreateSolidBrush(RGB(245,247,250));
    std::array<HWND,INPUT_COUNT> inputs{}, labels{};
    std::vector<std::pair<int,HWND>> controls;
    std::vector<Record> records;
    std::vector<Frame> frames;
    int selected=-1, frame=0, dpi=96, target=100, saved=0, resultCode=0;
    bool running=false, closing=false, playing=false;
    bool editing=false, hasEditor=false, stroking=false;
    Editor editor;Board savedBoard{},strokeBefore{},resultViewBoard{};Cell strokePiece=Empty,selectedPiece=Red;
    std::atomic_bool cancel{false}; std::thread worker;
    std::mutex mutex; std::deque<Event> events;
    GeneratorProgress progress{};
    std::filesystem::path exeDirectory, runDirectory;
    std::chrono::steady_clock::time_point started;
    double firstSeconds=-1, fifthSeconds=-1;
    double completedSeconds=0;
    bool testing=false;
    int closeAsks=0, closeAnswer=IDNO; // (testing: how often the question of an unsaved board was asked, and the answer it is given)
    Board closeAnswered{}; // the edited board as it was when the question was answered, the window closed while a search ran
    int uiTicks=0, errors=0;
    std::wstring state=L"設定を確認し、生成開始を押してください。";
    struct Button {
        int id;
        Caption caption;
    };
    size_t exported = 0, exportedTotal = 0;
    std::vector<std::pair<int, Caption>> captions;
    HWND addCaption(int id, const wchar_t* cls, Caption caption, DWORD style = 0, DWORD ex = 0) {
        captions.emplace_back(id, caption);
        return add(id, cls, caption.get(), style, ex);
    }
    std::wstring statusText() const {
        if (!state.empty()) return diagnostic(state);
        if (!exportedTotal)
            return tr(L"URL形式: ") + diagnostic(wide(urlFormatNames[int(urlFormat())])) +
                   tr(L"（次回生成・コピー・一覧保存に適用）");
        if (exported == exportedTotal)
            return tr(L"結果一覧の全") + std::to_wstring(exported) + tr(L"件を選択形式で保存しました。");
        return tr(L"結果一覧の") + std::to_wstring(exported) + tr(L"件を選択形式で保存しました（10×18の") +
               std::to_wstring(exportedTotal - exported) + tr(L"件はURLにできないため除きました）。");
    }
    std::wstring frameText(const Frame& f) const {
        using Stage = Frame::Stage;
        std::wstring value;
        auto wave = std::to_wstring(f.chain);
        if (ui::inEnglish()) wave = L"Wave " + wave;
        switch (f.stage) {
        case Stage::Editing:
            return tr(L"編集中");
        case Stage::Ready:
            value = tr(L"編集盤面（開始前）");
            break;
        case Stage::Settled:
            value = tr(L"初期落下後");
            break;
        case Stage::Firing:
            return tr(L"発火直前: ") + std::to_wstring(records[selected].targetChain()) + tr(L"連鎖");
        case Stage::Cleared:
            value = wave + (editing ? tr(L"連鎖: 消去・変化後") : tr(L"連鎖目: 消去後・落下前"));
            break;
        case Stage::Dropped:
            value = wave + (editing ? tr(L"連鎖: 落下後") : tr(L"連鎖目: 落下後"));
            break;
        case Stage::AllClear:
            return tr(L"連鎖終了: 全消し");
        case Stage::Extras:
            return tr(L"連鎖終了: 余剰が残る");
        }
        if (editing && frame + 1 == int(frames.size())) value += tr(L" / シミュレーション終了");
        return value;
    }
    void addRow(const Record& r, size_t index) {
        int cells = r.pieces();
        auto label = std::to_wstring(index + 1) + L".  " + (r.wide ? L"10×18 / " : L"") +
                     std::to_wstring(r.targetChain()) + tr(L"連鎖 / ") + std::to_wstring(cells) + tr(L"個 / 余剰") +
                     std::to_wstring(cells - 4 * r.targetChain());
        SendMessageW(get(RESULTS), LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    void choices(int id, std::initializer_list<const wchar_t*> values, int fallback = 0) {
        auto box = get(id);
        auto current = SendMessageW(box, CB_GETCURSEL, 0, 0);
        SendMessageW(box, CB_RESETCONTENT, 0, 0);
        for (auto value : values)
            SendMessageW(box, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value));
        SendMessageW(box, CB_SETCURSEL, current == CB_ERR ? fallback : current, 0);
    }
    void applyLanguage() {
        auto choice = SendMessageW(get(LANGUAGE), CB_GETCURSEL, 0, 0);
        ui::english = choice == 2 || (choice == 0 && PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_JAPANESE);
        put(window, tr(L"Juraic Field 盤面ジェネレーター"));
        for (auto [id, value] : captions) {
            if (id == OUTPUT_RUN && !runDirectory.empty()) continue;
            if ((id == DETAIL || id == FRAME_LABEL) && !frames.empty()) continue;
            put(id, value.get());
        }
        choices(FIELD_SIZE, {tr(L"6列×12段"), tr(L"10列×18段")});
        choices(SPEED, {tr(L"ゆっくり 900ms"), tr(L"標準 450ms"), tr(L"速い 150ms")}, 1);
        choices(URL_FORMAT, {tr(L"石川"), tr(L"対戦パーク"), tr(L"mattulwan系（pndsngミラー）")});
        auto list = get(RESULTS);
        auto top = SendMessageW(list, LB_GETTOPINDEX, 0, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < records.size(); ++i)
            addRow(records[i], i);
        SendMessageW(list, LB_SETCURSEL, selected, 0);
        SendMessageW(list, LB_SETTOPINDEX, top, 0);
        selectPiece(selectedPiece);
        put(PLAY, playing ? tr(L"停止") : tr(L"再生"));
        capacity();
        showFrame();
        updateEnabled();
        metrics();
    }
    ~App(){cancel=true;if(worker.joinable())worker.join();DeleteObject(font);DeleteObject(titleFont);DeleteObject(pieceFont);DeleteObject(background);}
    int s(int v) const{return MulDiv(v,dpi,96);}
    HWND get(int id) const {for(auto p:controls)if(p.first==id)return p.second;return nullptr;}
    HWND add(int id,const wchar_t* cls,const wchar_t* caption,DWORD style=0,DWORD ex=0) {
        HWND h=CreateWindowExW(ex,cls,caption,WS_CHILD|WS_VISIBLE|style,0,0,0,0,window,reinterpret_cast<HMENU>(intptr_t(id)),nullptr,nullptr);
        if(!h) throw std::runtime_error("コントロールを作成できません。");
        SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);controls.push_back({id,h});return h;
    }
    void place(HWND h,int x,int y,int w,int hgt){SetWindowPos(h,nullptr,s(x),s(y),s(w),s(hgt),SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOREDRAW|SWP_NOCOPYBITS);}
    void place(int id,int x,int y,int w,int hgt){place(get(id),x,y,w,hgt);}
    void put(HWND ctl,const std::wstring& value){if(text(ctl)!=value)SetWindowTextW(ctl,value.c_str());}
    void put(int id,const std::wstring& value){put(get(id),value);}
    void error(const std::exception& e) {
        ++errors;
        state = wide(e.what());
        auto message = statusText();
        put(STATE, message);
        if (!testing) MessageBoxW(window, message.c_str(), tr(L"入力・保存エラー"), MB_OK | MB_ICONERROR);
    }
    bool wideSelected() const{return SendMessageW(get(FIELD_SIZE),CB_GETCURSEL,0,0)==1;}
    GeneratorConfig settings(){std::array<std::string,INPUT_COUNT> t;for(int i=0;i<INPUT_COUNT;++i)t[i]=utf8(text(inputs[i]));return parseInputs(t,wideSelected());}
    void setSettings(const GeneratorConfig& c){
        const std::array<std::string,INPUT_COUNT> t{std::to_string(c.targetChain),std::to_string(c.targetSuccessCount),std::to_string(c.initialSeed),std::to_string(c.colorCount),std::to_string(c.minExtraPieces),std::to_string(c.maxExtraPieces),std::to_string(c.beamWidth),std::to_string(c.candidatesPerParent),std::to_string(c.restarts),std::to_string(c.threads)};
        for(int i=0;i<INPUT_COUNT;++i)SetWindowTextW(inputs[i],wide(t[i]).c_str()); SendMessageW(get(FIELD_SIZE),CB_SETCURSEL,c.wide()?1:0,0); capacity();
    }
    void capacity(){
        auto t=utf8(text(inputs[0]));GeneratorConfig c;if(wideSelected())c.fieldColumns=G10::W,c.fieldRows=G10::CLEAR_H;
        const std::wstring range = std::wstring(tr(L"連鎖数は1〜")) + std::to_wstring(c.maxChain()) + tr(L"です。");
        put(labels[0], tr(L"連鎖数（1〜") + std::to_wstring(c.maxChain()) + tr(L"）"));
        try {
            int n = parsePositiveInt(t, "target_chain");
            put(CAPACITY, n >= 1 && n <= c.maxChain()
                              ? tr(L"余剰上限: ") + std::to_wstring(c.maxPieces() - 4 * n) + tr(L"個")
                              : range);
        } catch (...) {
            put(CAPACITY, range);
        }
    }
    void selectPiece(Cell value){
        selectedPiece=value;
        for (int i = 0; i <= Wall; ++i) {
            put(PIECE_FIRST + i, std::wstring(paletteLabels[i].get()) + (i == value ? tr(L"（選択中）") : L""));
            InvalidateRect(get(PIECE_FIRST + i), nullptr, TRUE);
        }
    }
    void paintPiece(HDC dc,RECT box,Cell value){
        int dcState=SaveDC(dc);SetBkMode(dc,TRANSPARENT);
        int d=std::min(box.right-box.left,box.bottom-box.top)-s(6);
        int x=(box.left+box.right-d)/2,y=(box.top+box.bottom-d)/2;
        COLORREF colors[]={RGB(205,215,225),RGB(221,55,55),RGB(0,140,105),RGB(0,86,156),RGB(226,197,0),RGB(137,44,113),RGB(150,155,165),RGB(180,140,10),RGB(100,110,120),RGB(45,55,65),RGB(111,73,40)};
        auto c=colors[value];auto brush=CreateSolidBrush(c);auto pen=CreatePen(PS_SOLID,s(1),RGB(GetRValue(c)*2/3,GetGValue(c)*2/3,GetBValue(c)*2/3));SelectObject(dc,brush);SelectObject(dc,pen);
        if(value==Empty){POINT corners[]={{x,y+d*2/3},{x+d*2/3,y},{x+d,y+d/3},{x+d/3,y+d}};Polygon(dc,corners,4);MoveToEx(dc,x+d/3,y+d/3,nullptr);LineTo(dc,x+d*2/3,y+d*2/3);}
        else if(value==Hard||value==Wall)RoundRect(dc,x,y,x+d,y+d,s(4),s(4));
        else Ellipse(dc,x,y,x+d,y+d);
        if(value>=Red&&value<=Garbage){
            SelectObject(dc,GetStockObject(WHITE_BRUSH));SelectObject(dc,GetStockObject(NULL_PEN));
            for(int eye=0;eye<2;++eye){int ex=x+d*(eye?52:25)/100;Ellipse(dc,ex,y+d/4,ex+d/4,y+d*3/5);SelectObject(dc,GetStockObject(BLACK_BRUSH));Ellipse(dc,ex+d/9,y+d/3,ex+d/5,y+d/2);SelectObject(dc,GetStockObject(WHITE_BRUSH));}
        }
        if(value){SelectObject(dc,pieceFont);SetTextColor(dc,value==Yellow?RGB(40,40,25):RGB(255,255,255));RECT label{x,y+(value<=Garbage?d*3/5:0),x+d,y+d};wchar_t letter=pieceLetters[value];DrawTextW(dc,&letter,1,&label,DT_CENTER|DT_VCENTER|DT_SINGLELINE);}
        RestoreDC(dc,dcState);DeleteObject(brush);DeleteObject(pen);
    }
    void paintPalette(const DRAWITEMSTRUCT& item){
        int value=int(item.CtlID)-PIECE_FIRST;HDC dc=item.hDC;int dcState=SaveDC(dc);RECT box=item.rcItem;
        bool chosen=value==selectedPiece;auto b=CreateSolidBrush(chosen?RGB(215,236,255):RGB(255,255,255));FillRect(dc,&box,b);DeleteObject(b);
        auto p=CreatePen(PS_SOLID,s(chosen?2:1),chosen?RGB(0,101,176):RGB(181,192,204));SelectObject(dc,p);SelectObject(dc,GetStockObject(NULL_BRUSH));Rectangle(dc,box.left,box.top,box.right,box.bottom);
        RECT icon{(box.left+box.right)/2-s(19),box.top+s(2),(box.left+box.right)/2+s(19),box.top+s(40)};paintPiece(dc,icon,Cell(value));
        SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(25, 40, 59));
        RECT label{box.left, box.top + s(40), box.right, box.bottom - s(2)};
        DrawTextW(dc, paletteLabels[value].get(), -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if(item.itemState&ODS_FOCUS){InflateRect(&box,-s(4),-s(4));DrawFocusRect(dc,&box);}
        RestoreDC(dc,dcState);DeleteObject(p);
    }
    void create(){
        dpi=int(GetDpiForWindow(window));
        font=CreateFontW(-s(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Yu Gothic UI");
        titleFont=CreateFontW(-s(21),0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Yu Gothic UI");
        pieceFont=CreateFontW(-s(10),0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Yu Gothic UI");
        wchar_t path[32768];GetModuleFileNameW(nullptr,path,32768);exeDirectory=std::filesystem::path(path).parent_path();
        addCaption(1, L"STATIC", L"盤面ジェネレーター", SS_LEFT);
        SendMessageW(get(1), WM_SETFONT, reinterpret_cast<WPARAM>(titleFont), TRUE);
        static constexpr Caption names[] = {
            L"連鎖数（1〜19）", L"生成目標（件）", L"探索seed（uint64）", L"色数（3〜5）", L"余剰 下限",
            L"余剰 上限",       L"beam_width",     L"親ごとの候補数",     L"試行上限",     L"スレッド数（0=自動）"};
        for (int i = 0; i < INPUT_COUNT; ++i) {
            labels[i] = add(200 + i, L"STATIC", names[i].get());
            inputs[i] = add(300 + i, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
            SendMessageW(inputs[i], EM_SETLIMITTEXT, 20, 0);
        }
        addCaption(FIELD_LABEL, L"STATIC", L"盤面");
        add(FIELD_SIZE, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL);

        add(CAPACITY,L"STATIC",L"");
        static constexpr Button mainButtons[] = {{LOAD_CONFIG, L"設定を読込"},
                                                 {SAVE_CONFIG, L"名前を付けて保存"},
                                                 {DEFAULTS, L"初期値"},
                                                 {START, L"生成開始"},
                                                 {CANCEL, L"中断"},
                                                 {FOLDER, L"保存先を選択"},
                                                 {OPEN_FOLDER, L"今回の保存先を開く"},
                                                 {LOAD_RESULT, L"保存結果を読込"},
                                                 {COPY_URL, L"URLコピー"},
                                                 {OPEN_URL, L"URLを開く"},
                                                 {EXPORT_URLS, L"一覧のURLを保存"},
                                                 {PREV, L"◀ 前へ"},
                                                 {NEXT, L"次へ ▶"},
                                                 {PLAY, L"再生"},
                                                 {IGNITE, L"発火へ"},
                                                 {LAST, L"終了へ"}};
        for (auto [id, caption] : mainButtons)
            addCaption(id, L"BUTTON", caption, WS_TABSTOP);
        add(OUTPUT_BASE,L"EDIT",(exeDirectory/L"results").c_str(),ES_AUTOHSCROLL|WS_TABSTOP,WS_EX_CLIENTEDGE);
        addCaption(OUTPUT_RUN, L"EDIT", L"実行ごとに新しいフォルダーへ保存します。", ES_AUTOHSCROLL | ES_READONLY,
                   WS_EX_CLIENTEDGE);
        add(STATE, L"STATIC", state.c_str());
        addCaption(COUNT, L"STATIC", L"0 / 100 件");
        add(PROGRESS, PROGRESS_CLASSW, L"");
        add(RESULTS,L"LISTBOX",L"",LBS_NOTIFY|WS_VSCROLL|WS_TABSTOP|LBS_NOINTEGRALHEIGHT,WS_EX_CLIENTEDGE);
        addCaption(DETAIL, L"EDIT", L"生成結果を選ぶと構築手順を表示します。",
                   ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL, WS_EX_CLIENTEDGE);
        addCaption(FRAME_LABEL, L"STATIC", L"盤面: 6列 × 13段");
        add(SLIDER,TRACKBAR_CLASSW,L"",WS_TABSTOP|TBS_HORZ|TBS_NOTICKS);
        add(SPEED,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST);

        addCaption(10, L"STATIC", L"保存・コピーするURL形式");
        add(URL_FORMAT,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL);

        static constexpr Button editorButtons[] = {{EDIT_MODE, L"盤面編集"},
                                                   {NEW_BOARD, L"盤面をクリア"},
                                                   {LOAD_BOARD, L"編集盤面を読込"},
                                                   {SAVE_BOARD, L"編集盤面を保存"},
                                                   {CLONE_BOARD, L"結果の表示盤面を取込"},
                                                   {UNDO, L"元に戻す"},
                                                   {REDO, L"やり直し"}};
        for (auto [id, caption] : editorButtons)
            addCaption(id, L"BUTTON", caption, WS_TABSTOP);
        for (int i = 0; i <= Wall; ++i)
            add(PIECE_FIRST + i, L"BUTTON", paletteLabels[i].get(), WS_TABSTOP | BS_OWNERDRAW);
        selectPiece(Red);
        addCaption(EDIT_HELP, L"STATIC", L"左クリック/ドラッグ: 配置  /  右クリック: 消す");
        board = addCaption(3, L"JuraicFieldBoard", L"6×13盤面", 0);
        addCaption(4, L"STATIC", L"13段目は消去対象外・落下対象。白い輪: 最初に消える4個 / 黄色の輪: 最後に置く1組。");
        addCaption(5, L"STATIC", L"黄色の輪の1組を最後に置くと発火します。盤面と連鎖はエンジンで検証済みです。");
        addCaption(6, L"STATIC", L"保存先（毎回、新規フォルダー）");
        addCaption(7, L"STATIC", L"結果一覧 / 選択して再生");
        addCaption(8, L"STATIC", L"探索詳細");
        addCaption(9, L"STATIC", L"↑ 前へ / F 次へ / Space 再生・停止");
        add(LANGUAGE_LABEL, L"STATIC", L"言語 / Language");
        add(LANGUAGE, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST);
        for (auto option : {L"自動 (Auto)", L"日本語", L"English"})
            SendMessageW(get(LANGUAGE), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option));
        SendMessageW(get(LANGUAGE), CB_SETCURSEL, 0, 0);
        for (int i = 0; i < INPUT_COUNT; ++i)
            captions.emplace_back(200 + i, names[i]);
        applyLanguage();
        setSettings(defaults());layout();updateEnabled();SetTimer(window,1,100,nullptr);
    }
    void layout(){
        RECT r;GetClientRect(window,&r);if(r.right<=0||r.bottom<=0)return;int w=MulDiv(r.right,96,dpi),h=MulDiv(r.bottom,96,dpi);int right=642,rw=std::max(280,w-right-18);
        place(LANGUAGE_LABEL, w - 295, 20, 132, 26);
        place(LANGUAGE, w - 160, 15, 142, 132);
        place(1, 18, 14, 400, 36);
        place(FIELD_LABEL, 18, 59, 133, 25);
        place(FIELD_SIZE, 153, 54, 144, 120);
        for(int i=0;i<INPUT_COUNT;++i){int y=90+i*37+(i>=6?43:0);place(labels[i],18,y+5,133,25);place(inputs[i],153,y,144,30);}
        place(CAPACITY,18,314,280,24);place(8,18,337,280,22);
        place(LOAD_CONFIG,18,512,92,31);place(SAVE_CONFIG,115,512,182,31);place(DEFAULTS,18,553,75,31);place(START,100,553,119,31);place(CANCEL,226,553,71,31);
        place(6,18,597,280,24);place(OUTPUT_BASE,18,624,279,30);place(FOLDER,18,662,125,30);place(OPEN_FOLDER,150,662,147,30);
        place(OUTPUT_RUN,18,h-139,w-36,28);place(COUNT,18,h-103,w-36,24);place(PROGRESS,18,h-75,w-36,14);place(STATE,18,h-50,w-36,36);
        place(7,right,88,rw,25);place(LOAD_RESULT,right,120,146,30);place(EDIT_MODE,right+154,120,rw-154,30);place(RESULTS,right,160,rw,166);
        int third=(rw-12)/3;place(NEW_BOARD,right,160,third,30);place(LOAD_BOARD,right+third+6,160,third,30);place(SAVE_BOARD,right+2*(third+6),160,third,30);
        int half=(rw-12)/2,quarter=(rw-half-12)/2;place(CLONE_BOARD,right,197,half,30);place(UNDO,right+half+6,197,quarter,30);place(REDO,right+half+quarter+12,197,rw-half-quarter-12,30);
        for(int i=0;i<=Wall;++i){int col=i%6;place(PIECE_FIRST+i,right+col*rw/6,232+(i/6)*66,(col+1)*rw/6-col*rw/6-4,60);}
        place(EDIT_HELP,right,364,rw,32);
        place(10,right,400,rw,22);place(URL_FORMAT,right,425,rw,140);
        place(COPY_URL,right,465,100,31);place(OPEN_URL,right+107,465,100,31);place(EXPORT_URLS,right+214,465,rw-214,31);
        place(DETAIL,right,509,rw,std::max(100,h-669));
        place(FRAME_LABEL,325,94,300,34);int cell=std::min(37,std::max(20,(h-490)/13));int bh=13*cell+24;
        place(board,321,130,306,bh);
        int y=140+bh;place(SLIDER,321,y,300,28);place(IGNITE,321,y+33,146,31);place(LAST,472,y+33,146,31);
        place(PREV,321,y+72,91,31);place(PLAY,420,y+72,91,31);place(NEXT,519,y+72,99,31);place(SPEED,321,y+112,297,120);
        place(9,right,h-154,rw,24);place(4,321,71,650,18);place(5,18,h-177,w-36,24);
        // Repaint vacated parent areas and every child after moving them. Copying
        // old control pixels leaves text trails during interactive resizing.
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN|RDW_UPDATENOW);
    }
    void updateEnabled(){
        for(HWND i:inputs)EnableWindow(i,!running);
        for(int id:{START,LOAD_CONFIG,SAVE_CONFIG,DEFAULTS,FOLDER,OUTPUT_BASE,URL_FORMAT,FIELD_SIZE})EnableWindow(get(id),!running);
        EnableWindow(get(EXPORT_URLS),!running&&(editing||!records.empty()));
        EnableWindow(get(CANCEL),running&&!cancel);EnableWindow(get(OPEN_FOLDER),!runDirectory.empty());
        for(int id:{COPY_URL,OPEN_URL,PREV,NEXT,PLAY,IGNITE,LAST,SLIDER})EnableWindow(get(id),editing||selected>=0);
        if(!editing&&selected>=0&&records[selected].wide)for(int id:{COPY_URL,OPEN_URL})EnableWindow(get(id),FALSE); // (no site shows 10 x 18)
        ShowWindow(get(RESULTS),editing?SW_HIDE:SW_SHOW);
        for(int id:{NEW_BOARD,LOAD_BOARD,SAVE_BOARD,CLONE_BOARD,UNDO,REDO,EDIT_HELP})ShowWindow(get(id),editing?SW_SHOW:SW_HIDE);
        for(int i=0;i<=Wall;++i)ShowWindow(get(PIECE_FIRST+i),editing?SW_SHOW:SW_HIDE);
        EnableWindow(get(UNDO),!editor.undo.empty());EnableWindow(get(REDO),!editor.redo.empty());EnableWindow(get(CLONE_BOARD),selected>=0);
        put(EDIT_MODE, editing ? tr(L"結果表示へ戻る") : tr(L"盤面編集"));
        put(EXPORT_URLS, editing ? tr(L"編集盤面URLを保存") : tr(L"一覧のURLを保存"));
        put(7, editing ? tr(L"盤面編集 / パレットで種類を選択") : tr(L"結果一覧 / 選択して再生"));
        put(IGNITE, editing ? tr(L"編集盤面へ") : tr(L"発火へ"));
        const std::wstring hidden = ui::inEnglish() ? tr(L"段目") + std::to_wstring(shownBoard().height)
                                                    : std::to_wstring(shownBoard().height) + L"段目";
        put(4, editing ? hidden + tr(L"は消去対象外。壁は固定、その他は落下。")
                       : hidden + tr(L"は消去対象外・落下対象。白い輪: 最初に消える4個 / 黄色の輪: 最後に置く1組。"));
        put(5, editing ? tr(L"種類を選んで盤面へ配置。「再生」「次へ」で連鎖を確認できます。")
                       : tr(L"黄色の輪の1組を最後に置くと発火します。盤面と連鎖はエンジンで検証済みです。"));
        if(editing){auto reason=urlUnavailableReason(editor.board,urlFormat());for(int id:{COPY_URL,OPEN_URL,EXPORT_URLS})EnableWindow(get(id),reason.empty()&&(id!=EXPORT_URLS||!running));}
    }
    std::filesystem::path chooseFile(bool save,bool config){
        wchar_t path[32768]{};OPENFILENAMEW o{sizeof(o)};o.hwndOwner=window;o.lpstrFile=path;o.nMaxFile=32768;
        o.lpstrFilter = config ? tr(L"設定ファイル (*.ini)\0*.ini\0すべて\0*.*\0") : tr(L"検証済み盤面\0*.jfchain\0\0");
        o.lpstrDefExt=config?L"ini":L"jfchain";o.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
        if(save?GetSaveFileNameW(&o):GetOpenFileNameW(&o))return path;return {};
    }
    void chooseFolder(){
        BROWSEINFOW b{};
        b.hwndOwner = window;
        b.lpszTitle = tr(L"生成結果の保存先（中に実行ごとのフォルダーを作成）");
        b.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        if(auto id=SHBrowseForFolderW(&b)){wchar_t path[MAX_PATH];if(SHGetPathFromIDListW(id,path))put(OUTPUT_BASE,path);CoTaskMemFree(id);}
    }
    // wake: the window is told at once (a PUMP message); otherwise the event waits for the timer of 100 ms,
    // which takes all that are there (drain). A message for every board found filled the message queue when
    // a search found boards faster than the window showed them (seen on a PC under load, about
    // 660 boards a second): posted messages go before clicks and timers, so neither the cancel button nor
    // the self-test's pump got through, and the window did not respond until the search was over.
    void post(Event e,bool wake=true){ {std::lock_guard lock(mutex);events.push_back(std::move(e));}if(wake)PostMessageW(window,PUMP,0,0); }
    void start(){
        if(running)return;
        const auto format=urlFormat();
        auto c=settings(); auto base=std::filesystem::absolute(std::filesystem::path(text(get(OUTPUT_BASE))));
        std::filesystem::create_directories(base);
        SYSTEMTIME st;GetLocalTime(&st);wchar_t name[100];swprintf_s(name,L"run-%04u%02u%02u-%02u%02u%02u-%03u-%lu",st.wYear,st.wMonth,st.wDay,st.wHour,st.wMinute,st.wSecond,st.wMilliseconds,GetCurrentProcessId());
        runDirectory=base/name;if(!std::filesystem::create_directory(runDirectory))throw std::runtime_error("新規の保存先を作成できません。");
        writeConfig(runDirectory/L"config.ini",c);const bool wideRun=c.wide();
        if(!wideRun){std::ofstream meta(runDirectory/L"url-format.txt",std::ios::binary);meta<<urlFormatIds[int(format)]<<'\n';if(!meta)throw std::runtime_error("URL形式を保存できません。");}
        if(worker.joinable())worker.join();cancel=false;closing=false;running=true;target=c.targetSuccessCount;saved=0;resultCode=0;
        firstSeconds=fifthSeconds=-1;completedSeconds=0;started=std::chrono::steady_clock::now();state=L"探索中";
        {std::lock_guard lock(mutex);progress={};}
        put(OUTPUT_RUN,runDirectory.wstring());updateEnabled();
        // (if the thread cannot be started, the window leaves the running state again before the error is shown)
        try{worker=std::thread([this,dir=runDirectory,format,wideRun]{
            try {
                std::ofstream log(dir/L"generator.log",std::ios::binary);if(!log)throw std::runtime_error("ログを作成できません。");
                // (a 10 x 18 result has no URL: its board code is in boards_10x18.txt, written by the engine)
                std::ofstream urls;if(!wideRun){urls.open(dir/L"simulator_urls.txt",std::ios::binary);if(!urls)throw std::runtime_error("選択形式のURL一覧を作成できません。");}
                // Only the worker uses the engine's human-readable log. UI data uses hooks.
                struct Redirect {std::streambuf* out,*err;Redirect(std::ostream& l):out(std::cout.rdbuf(l.rdbuf())),err(std::cerr.rdbuf(l.rdbuf())){}~Redirect(){std::cout.flush();std::cerr.flush();std::cout.rdbuf(out);std::cerr.rdbuf(err);}} redirect(log);
                GeneratorHooks hooks;hooks.cancel=&cancel;
                hooks.progress=[this](const GeneratorProgress& p){std::lock_guard lock(mutex);progress=p;};
                hooks.savedWide=[this,dir](const WideSolution& solution,uint64_t seed,int count){
                    auto path=dir/(L"board-"+std::to_wstring(count)+L".jfchain");saveRecord(path,solution,seed);
                    Record r;r.wide=true;r.wideSolution=solution;r.seed=seed;r.path=path;post({Event::Saved,std::move(r)},count<=8);
                };
                hooks.saved=[this,dir,format,&urls](const Solution& solution,uint64_t seed,int count){
                    auto path=dir/(L"board-"+std::to_wstring(count)+L".jfchain");saveRecord(path,solution,seed);
                    urls<<simulatorUrl(solution.field,format)<<'\n';urls.flush();if(!urls)throw std::runtime_error("選択形式のURL一覧の書き込みに失敗しました。");
                    post({Event::Saved,{solution,seed,path}},count<=8); // (the first boards are shown at once, the rest by the timer)
                };
                int code=runGenerator(dir/L"config.ini",&hooks,dir);post({Event::Done,{},code});
            }catch(const std::exception& e){post({Event::Done,{},2,e.what()});}
        });}catch(const std::system_error&){running=false;resultCode=2;completedSeconds=0;updateEnabled();throw std::runtime_error("生成のスレッドを開始できません。");}
    }
    void select(int n){
        if(n<0 || n>=int(records.size()))return;stopPlay();editing=false;selected=n;frames=timeline(records[n]);frame=0;
        SendMessageW(get(RESULTS),LB_SETCURSEL,n,0);SendMessageW(get(SLIDER),TBM_SETRANGE,TRUE,MAKELPARAM(0,int(frames.size()-1)));showFrame();updateEnabled();
    }
    void append(Record r,bool update=true){ // update=false: the caller brings the controls up to date itself (a row of results)
        addRow(r, records.size());

        records.push_back(std::move(r));
        if (selected < 0 && !editing)
            select(int(records.size() - 1));
        else if (update)
            updateEnabled();
    }
    void drain(){
        std::deque<Event> pending;{std::lock_guard lock(mutex);pending.swap(events);}
        if(pending.empty()&&!running)return;
        const bool many=pending.size()>16;bool added=false;
        if(many)SendMessageW(get(RESULTS),WM_SETREDRAW,FALSE,0);
        for(auto& e:pending){
            if(e.kind==Event::Saved){++saved;double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();if(saved==1)firstSeconds=elapsed;if(saved==5)fifthSeconds=elapsed;append(std::move(e.record),false);added=true;}
            else{running=false;completedSeconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();resultCode=e.code;if(worker.joinable())worker.join();state=e.code==0?L"目標達成":e.code==1?L"試行上限: 部分成果を保存しました。":e.code==3?L"中断: 部分成果を保存しました。":L"エラー: 今回の保存先のgenerator.logを確認してください。";if(!e.error.empty())state+=L" "+wide(e.error);updateEnabled();if(closing){closing=false;endStroke();if((hasEditor&&editor.board==closeAnswered)||confirmClose()){DestroyWindow(window);return;}}} // (the editor stays usable while the search ends: asked again only when the board was edited since the answer)
        }
        if(many){SendMessageW(get(RESULTS),WM_SETREDRAW,TRUE,0);InvalidateRect(get(RESULTS),nullptr,TRUE);}
        if(added)updateEnabled();
        metrics();
    }
    void metrics(){
        GeneratorProgress p;{std::lock_guard lock(mutex);p=progress;}
        double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
        if(!running)seconds=completedSeconds;
        std::wostringstream o;
        o << saved << L" / " << target << (ui::inEnglish() && target == 1 ? L" board" : tr(L"件"));
        if (started != std::chrono::steady_clock::time_point{}) {
            o << L"  |  " << std::fixed << std::setprecision(1) << seconds << tr(L"秒  |  ") << std::setprecision(2)
              << (seconds > 0 ? saved / seconds : 0) << tr(L"件/秒");
            if (firstSeconds >= 0) o << tr(L"  |  初回 ") << firstSeconds << tr(L"秒");
            if (fifthSeconds >= 0) o << tr(L"  |  5件目 ") << fifthSeconds << tr(L"秒");
        }
        put(COUNT,o.str());int position=target?int(100.0*saved/target):0;if(SendMessageW(get(PROGRESS),PBM_GETPOS,0,0)!=position)SendMessageW(get(PROGRESS),PBM_SETPOS,position,0);
        std::wstring st = statusText();
        if (running)
            st += tr(L"  |  試行 ") + std::to_wstring(p.attempt) + L"/" + std::to_wstring(p.totalAttempts) +
                  tr(L"  |  段階 ") + std::to_wstring(p.depth) + L"/" + std::to_wstring(p.targetChain) + L"  " +
                  (ui::inEnglish() ? L"" : wide(p.phase));
        put(STATE, st);
    }
    void showFrame(){
        if(frames.empty())return;const auto& f=frames[frame];
        if (editing) {
            put(FRAME_LABEL,
                frameText(f) + L" [" + std::to_wstring(frame) + L"/" + std::to_wstring(frames.size() - 1) + L"]");
            SendMessageW(get(SLIDER), TBM_SETRANGE, TRUE, MAKELPARAM(0, int(frames.size() - 1)));
            SendMessageW(get(SLIDER), TBM_SETPOS, TRUE, frame);
            auto reason = urlUnavailableReason(editor.board, urlFormat());
            std::wstring detail =
                tr(L"編集盤面 / ") + std::to_wstring(f.chain) + tr(L"連鎖 / ") + std::to_wstring(f.score) +
                tr(L"点\r\n") + (editor.board == savedBoard ? tr(L"保存状態と一致\r\n") : tr(L"未保存の変更あり\r\n")) +
                tr(L"\r\nおじゃま: 隣の色消去で消える\r\n得点: 消去時50点（1個につき1回）\r\nかた: 1方向でおじゃま、2方向で消去\r\n鉄: 消えない・落下する\r\n壁: 消えない・固定\r\n\r\nURLは計算開始前の編集盤面。\r\n");
            if (!reason.empty()) {
                detail += tr(L"\r\n出力不可: ") + diagnostic(wide(reason));
                if (!editor.board.wide() || !ui::inEnglish()) detail += tr(L"\r\nmattulwan系を選択してください。");
            }
            put(DETAIL, detail);
            InvalidateRect(board, nullptr, FALSE);
            updateEnabled();
            return;
        }
        if(selected<0)return;resultViewBoard=f.board;const auto& rec=records[selected];
        put(FRAME_LABEL,
            frameText(f) + L"  [" + std::to_wstring(frame) + L"/" + std::to_wstring(frames.size() - 1) + L"]");
        SendMessageW(get(SLIDER), TBM_SETPOS, TRUE, frame);
        int cells=rec.pieces(),chain=rec.targetChain();
        std::wostringstream o;
        o << tr(L"盤面・連鎖・最後の1組: エンジン検証済み\r\n") << tr(L"探索seed: ") << rec.seed << L"\r\n";
        if (rec.wide) o << tr(L"盤面: 10列×18段（＋隠れ1段）\r\n");
        o << chain << tr(L"連鎖 / ") << cells << tr(L"個 / 余剰") << cells - 4 * chain << tr(L"個\r\n");
        o << tr(L"現在 ") << f.chain << L" / " << chain << tr(L"連鎖  ") << f.score << tr(L"点\r\n\r\n");
        o << tr(L"最初に消える4個（列,段）:\r\n ");
        for (Point q : rec.trigger())
            o << L" (" << q.first + 1 << L"," << q.second + 1 << L")";
        o << tr(L"\r\n\r\n最後に置く1組の候補（どれか1つで発火）:\r\n");
        bool firstOption=true;
        for (const auto& [vertical, cellsOfPair] : rec.lastPairs()) {
            o << (firstOption ? L"> " : L"  ") << (vertical ? tr(L"縦") : tr(L"横"));
            for (Point q : cellsOfPair)
                o << L" (" << q.first + 1 << L"," << q.second + 1 << L")";
            o << (firstOption ? tr(L"  ← 黄色の輪\r\n") : L"\r\n");
            firstOption = false;
        }
        o << (rec.wide
                  ? tr(L"\r\nこの1組を除いた盤面は何も消えず、5列目と6列目の18段目が空いていて、その1組がその場所へ届きます。\r\n")
                  : tr(L"\r\nこの1組を除いた盤面は何も消えず、3列目12段目が空いていて、その1組がその場所へ届きます。\r\n"));
        put(DETAIL,o.str());InvalidateRect(board,nullptr,FALSE);
    }
    void stopPlay() {
        playing = false;
        KillTimer(window, 2);
        put(PLAY, tr(L"再生"));
    }
    void play() {
        if ((selected < 0 && !editing) || frames.empty()) return;
        if (playing) {
            stopPlay();
            return;
        }
        if (editing && frames.size() == 1) frames = editorTimeline(editor.board);
        if (frame + 1 >= int(frames.size())) frame = 0;
        playing = true;
        put(PLAY, tr(L"停止"));
        int i = int(SendMessageW(get(SPEED), CB_GETCURSEL, 0, 0));
        SetTimer(window, 2, i == 0 ? 900 : i == 2 ? 150 : 450, nullptr);
        showFrame();
    }
    void moveFrame(int n){if((selected<0&&!editing)||frames.empty())return;stopPlay();if(editing&&frames.size()==1&&n>0)frames=editorTimeline(editor.board);frame=std::clamp(n,0,int(frames.size()-1));showFrame();}
    void editorView() {
        stopPlay();
        editing = hasEditor = true;
        frames = {{editor.board, {}, {}, Frame::Stage::Editing}};
        frame = 0;
        showFrame();
    }
    void toggleEditor() {
        if (editing) {
            stopPlay();
            editing = false;
            if (selected >= 0)
                select(selected);
            else {
                frames.clear();
                put(DETAIL, tr(L"生成結果を選択してください。"));
                InvalidateRect(board, nullptr, FALSE);
                updateEnabled();
            }
        } else {
            if (!hasEditor && !frames.empty()) editor.replace(frames[frame].board);
            editorView();
        }
    }
    std::filesystem::path boardFile(bool save) {
        wchar_t path[32768] = L"";
        OPENFILENAMEW o{sizeof(o)};
        o.hwndOwner = window;
        o.lpstrFile = path;
        o.nMaxFile = 32768;
        o.lpstrFilter = tr(L"編集盤面\0*.jfboard\0\0");
        o.lpstrDefExt = L"jfboard";
        o.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
        if (save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o)) return path;
        return {};
    }
    bool saveEditor(){auto path=boardFile(true);if(path.empty())return false;saveBoard(path,editor.board);savedBoard=editor.board;showFrame();return true;}
    bool confirmClose() {
        if (!hasEditor || editor.board == savedBoard) return true;
        int choice = testing ? (++closeAsks, closeAnswer)
                             : MessageBoxW(window, tr(L"編集盤面に未保存の変更があります。保存して終了しますか？"),
                                           tr(L"編集盤面の保存"), MB_YESNOCANCEL | MB_ICONQUESTION);
        return choice == IDNO || (choice == IDYES && saveEditor());
    }
    // The board shown: the frame of the result or of the editor, else the editor's board.
    const Board& shownBoard() const{return frames.empty()?editor.board:frames[frame].board;}
    // Where the cells of the shown board are drawn in the board control.
    struct Grid{int columns,rows,cell,left,top;};
    Grid grid() const{const Board& b=shownBoard();RECT r;GetClientRect(board,&r);int cell=std::min((r.right-s(35))/b.width,(r.bottom-s(24))/b.height);return {b.width,b.height,cell,(r.right-b.width*cell)/2+s(9),s(5)};}
    void drawCell(int px, int py, Cell piece) {
        if (!editing) return;
        const Grid g = grid();
        if (px < g.left || px >= g.left + g.columns * g.cell || py < g.top || py >= g.top + g.rows * g.cell) return;
        int x = (px - g.left) / g.cell, y = g.rows - 1 - (py - g.top) / g.cell;
        editor.board.cells[x][y] = piece;
        frames = {{editor.board, {}, {}, Frame::Stage::Editing}};
        frame = 0;
        showFrame();
    }
    void beginStroke(int x,int y,bool erase){if(!editing)return;if(stroking)endStroke();const Grid g=grid();if(x<g.left||x>=g.left+g.columns*g.cell||y<g.top||y>=g.top+g.rows*g.cell)return;stopPlay();SetFocus(board);strokeBefore=editor.board;if(!frames.empty())editor.board=frames[frame].board;strokePiece=erase?Empty:selectedPiece;stroking=true;SetCapture(board);drawCell(x,y,strokePiece);}
    void endStroke(){if(!stroking)return;stroking=false;auto after=editor.board;editor.board=strokeBefore;editor.replace(after);ReleaseCapture();showFrame();}
    UrlFormat urlFormat() const {auto n=SendMessageW(get(URL_FORMAT),CB_GETCURSEL,0,0);if(n<0||n>=3)throw std::runtime_error("URL形式を選択してください。");return UrlFormat(n);}
    std::string selectedUrl() const {return editing?simulatorUrl(editor.board,urlFormat()):selected>=0?simulatorUrl(records[selected].board(),urlFormat()):std::string{};}
    void exportUrls(){
        // Reject incompatible types before any dialog or file is opened.
        const auto boardUrl=editing?selectedUrl():std::string{};
        wchar_t path[32768]=L"simulator_urls.txt";OPENFILENAMEW o{sizeof(o)};o.hwndOwner=window;o.lpstrFile=path;o.nMaxFile=32768;
        o.lpstrTitle = tr(L"結果一覧の全件を選択形式で保存");
        o.lpstrFilter = tr(L"URL一覧 (*.txt)\0*.txt\0\0");
        o.lpstrDefExt = L"txt";
        o.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT;
        if (GetSaveFileNameW(&o)) {
            if (editing) {
                std::ofstream out(std::filesystem::path(path), std::ios::binary);
                out << boardUrl << '\n';
                out.flush();
                if (!out) throw std::runtime_error("URLを保存できません。");
                state = L"編集盤面URLを保存しました。";
            } else {
                const size_t written = writeSimulatorUrls(path, records, urlFormat());
                exported = written;
                exportedTotal = records.size();
                state.clear();
            }
            metrics();
        }
    }
    void copyUrl(){if(selected<0&&!editing)return;auto w=wide(selectedUrl());auto mem=GlobalAlloc(GMEM_MOVEABLE,(w.size()+1)*sizeof(wchar_t));if(!mem)throw std::runtime_error("クリップボードメモリ不足");auto p=GlobalLock(mem);if(!p){GlobalFree(mem);throw std::runtime_error("クリップボードメモリを取得できません");}memcpy(p,w.c_str(),(w.size()+1)*sizeof(wchar_t));GlobalUnlock(mem);if(!OpenClipboard(window)){GlobalFree(mem);throw std::runtime_error("クリップボードを開けません");}EmptyClipboard();if(!SetClipboardData(CF_UNICODETEXT,mem)){CloseClipboard();GlobalFree(mem);throw std::runtime_error("URLをコピーできません");}CloseClipboard();state=L"盤面のURLをコピーしました。";metrics();}
    void open(const std::wstring& path){if(reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)throw std::runtime_error("開けません: "+utf8(path));}
    void command(int id,int notification){
        if(stroking)endStroke();
        if (id == LANGUAGE && notification == CBN_SELCHANGE) {
            applyLanguage();
            return;
        }
        if(id==300 && notification==EN_CHANGE){capacity();return;}
        if(id==FIELD_SIZE && notification==CBN_SELCHANGE){capacity();return;}
        if(id==RESULTS && notification==LBN_SELCHANGE){select(int(SendMessageW(get(RESULTS),LB_GETCURSEL,0,0)));return;}
        if (id == URL_FORMAT && notification == CBN_SELCHANGE) {
            state.clear();
            exportedTotal = 0;
            updateEnabled();
            if (editing) showFrame();
            metrics();
            return;
        }
        if(notification!=BN_CLICKED && id!=SPEED)return;
        if(id>=PIECE_FIRST&&id<=PIECE_FIRST+Wall){selectPiece(Cell(id-PIECE_FIRST));return;}
        switch(id){
        case START:start();break;case CANCEL:cancel=true;state=L"中断処理中";updateEnabled();break;
        case DEFAULTS:if(!running)setSettings(defaults());break;
        case LOAD_CONFIG:if(!running){auto p=chooseFile(false,true);if(!p.empty()){auto c=loadConfig(p);setSettings(c);state=L"設定を読み込みました: "+p.wstring();}}break;
        case SAVE_CONFIG:if(!running){auto c=settings();auto p=chooseFile(true,true);if(!p.empty()){writeConfig(p,c);state=L"設定を保存しました: "+p.wstring();}}break;
        case FOLDER:if(!running)chooseFolder();break;case OPEN_FOLDER:if(!runDirectory.empty())open(runDirectory.wstring());break;
        case LOAD_RESULT:{auto p=chooseFile(false,false);if(!p.empty()){append(loadRecord(p));select(int(records.size()-1));}}break;
        case COPY_URL:copyUrl();break;case OPEN_URL:if(selected>=0||editing)open(wide(selectedUrl()));break;case EXPORT_URLS:if(!running)exportUrls();break;
        case EDIT_MODE:toggleEditor();break;case NEW_BOARD:editor.replace(emptyBoard(wideSelected()));editorView();break;
        case LOAD_BOARD:{auto p=boardFile(false);if(!p.empty()){auto b=loadBoard(p);editor.replace(b);savedBoard=b;editorView();}}break;
        case SAVE_BOARD:saveEditor();break;
        case CLONE_BOARD:if(selected>=0){editor.replace(resultViewBoard);editorView();}break;
        case UNDO:editor.back();editorView();break;case REDO:editor.forward();editorView();break;
        case PREV:moveFrame(frame-1);break;case NEXT:moveFrame(frame+1);break;case PLAY:play();break;
        case IGNITE:moveFrame(0);break;case LAST:if(editing&&frames.size()==1)frames=editorTimeline(editor.board);moveFrame(int(frames.size()-1));break;
        case SPEED:if(playing){stopPlay();play();}break;
        }
    }
    void paintBoard(HWND h,HDC printDC=nullptr){
        PAINTSTRUCT ps{};HDC dc=printDC?printDC:BeginPaint(h,&ps);RECT r;GetClientRect(h,&r);HDC mem=CreateCompatibleDC(dc);HBITMAP bmp=CreateCompatibleBitmap(dc,r.right,r.bottom);auto oldBmp=SelectObject(mem,bmp);
        auto bg=CreateSolidBrush(RGB(24,34,49));FillRect(mem,&r,bg);DeleteObject(bg);SelectObject(mem,font);SetBkMode(mem,TRANSPARENT);
        const Grid g=grid();const int cell=g.cell,left=g.left,top=g.top;
        const Frame* f=frames.empty()?nullptr:&frames[frame];
        auto gridPen=CreatePen(PS_SOLID,1,RGB(58,73,91));auto oldPen=SelectObject(mem,gridPen);auto oldBrush=SelectObject(mem,GetStockObject(NULL_BRUSH));
        for(int y=0;y<g.rows;++y){int yy=top+(g.rows-1-y)*cell;SetTextColor(mem,RGB(170,186,205));RECT nr{0,yy,left-s(3),yy+cell};auto n=std::to_wstring(y+1);DrawTextW(mem,n.c_str(),-1,&nr,DT_RIGHT|DT_VCENTER|DT_SINGLELINE);
            for(int x=0;x<g.columns;++x){int xx=left+x*cell;RECT box{xx,yy,xx+cell,yy+cell};if(y==g.rows-1){auto b=CreateSolidBrush(RGB(54,49,68));FillRect(mem,&box,b);DeleteObject(b);}Rectangle(mem,xx,yy,xx+cell,yy+cell);
                int v=f?f->board.cells[x][y]:0;
                if(v)paintPiece(mem,box,Cell(v));
                for(int ring=0;f&&ring<2;++ring){const auto& list=ring?f->pair:f->marked;if(std::find(list.begin(),list.end(),Point{x,y})==list.end())continue;int inset=ring?s(4):s(1);auto p=CreatePen(PS_SOLID,s(2),ring?RGB(255,221,51):RGB(255,255,255));SelectObject(mem,p);Ellipse(mem,xx+inset,yy+inset,xx+cell-inset,yy+cell-inset);SelectObject(mem,gridPen);DeleteObject(p);}
            }
        }
        SetTextColor(mem,RGB(170,186,205));for(int x=0;x<g.columns;++x){RECT nr{left+x*cell,top+g.rows*cell,left+(x+1)*cell,r.bottom};auto n=std::to_wstring(x+1);DrawTextW(mem,n.c_str(),-1,&nr,DT_CENTER|DT_SINGLELINE);}
        SelectObject(mem,oldPen);SelectObject(mem,oldBrush);DeleteObject(gridPen);BitBlt(dc,0,0,r.right,r.bottom,mem,0,0,SRCCOPY);SelectObject(mem,oldBmp);DeleteObject(bmp);DeleteDC(mem);if(!printDC)EndPaint(h,&ps);
    }
    void snapshot(const std::filesystem::path& path,bool live=false){
        RECT r;GetClientRect(window,&r);HDC dc=GetDC(window),mem=CreateCompatibleDC(dc);
        BITMAPINFO info{};info.bmiHeader={sizeof(BITMAPINFOHEADER),r.right,-r.bottom,1,32,BI_RGB};void* pixels=nullptr;
        HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);auto old=SelectObject(mem,bitmap);
        if(live)BitBlt(mem,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
        else {
            FillRect(mem, &r, background);
            RECT bounds{};
            POINT origin{};
            GetWindowRect(window, &bounds);
            ClientToScreen(window, &origin);
            int dcState = SaveDC(mem);
            if (!IsWindowVisible(window)) SetViewportOrgEx(mem, bounds.left - origin.x, bounds.top - origin.y, nullptr);
            SendMessageW(window, WM_PRINT, reinterpret_cast<WPARAM>(mem), PRF_CLIENT | PRF_CHILDREN | PRF_ERASEBKGND);
            RestoreDC(mem, dcState);
        }
        // A hidden drop-down omits the selection in WM_PRINT. Use its item bounds and current font.
        if (!live && !IsWindowVisible(window)) {
            int savedDC = SaveDC(mem);
            SelectObject(mem, font);
            SetBkMode(mem, TRANSPARENT);
            for (int id : {LANGUAGE, FIELD_SIZE, URL_FORMAT, SPEED}) {
                HWND box = get(id);
                COMBOBOXINFO info{sizeof(info)};
                GetComboBoxInfo(box, &info);
                RECT area = info.rcItem;
                MapWindowPoints(box, window, reinterpret_cast<POINT*>(&area), 2);
                area.left += s(2);
                SetTextColor(mem, GetSysColor(IsWindowEnabled(box) ? COLOR_WINDOWTEXT : COLOR_GRAYTEXT));
                DrawTextW(mem, text(box).c_str(), -1, &area, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            }
            RestoreDC(mem, savedDC);
        }
        GdiFlush(); // Complete GDI writes before reading the DIB's pixel memory.
        DWORD size=DWORD(r.right*r.bottom*4);BITMAPFILEHEADER file{0x4d42,DWORD(sizeof(BITMAPFILEHEADER)+sizeof(BITMAPINFOHEADER))+size,0,0,DWORD(sizeof(BITMAPFILEHEADER)+sizeof(BITMAPINFOHEADER))};
        std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(&file),sizeof(file));out.write(reinterpret_cast<const char*>(&info.bmiHeader),sizeof(info.bmiHeader));out.write(static_cast<const char*>(pixels),size);
        SelectObject(mem,old);DeleteObject(bitmap);DeleteDC(mem);ReleaseDC(window,dc);if(!out)throw std::runtime_error("プレビュー画像を保存できません。");
    }
};
App* app=nullptr;
struct PaintProbe {int textWrites=0,paints=0,erases=0,progressWrites=0;};
LRESULT CALLBACK probeProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data){
    auto& probe=*reinterpret_cast<PaintProbe*>(data);if(m==WM_SETTEXT)++probe.textWrites;if(m==WM_PAINT)++probe.paints;if(m==WM_ERASEBKGND)++probe.erases;if(m==PBM_SETPOS)++probe.progressWrites;return DefSubclassProc(h,m,w,l);
}
// A native integration test drives this app's own commands and message pump.
// It does not inspect or manipulate other applications.
int selfTest(App& a,const std::filesystem::path& root) {
    std::filesystem::create_directories(root);std::ofstream report(root/L"gui-test.txt",std::ios::binary);
    auto check=[&](bool v,const char* name){report<<(v?"PASS ":"FAIL ")<<name<<'\n';report.flush();if(!v)throw std::runtime_error(name);};
    auto pump=[&]{MSG msg;while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){if(msg.message!=WM_QUIT){TranslateMessage(&msg);DispatchMessageW(&msg);}}};
    const auto clockSeconds=[]{return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();};
    const auto processorSeconds=[]{FILETIME made,ended,kernel,user;if(!GetProcessTimes(GetCurrentProcess(),&made,&ended,&kernel,&user))return 1e9;const auto of=[](FILETIME t){return double(uint64_t(t.dwHighDateTime)<<32|t.dwLowDateTime)*1e-7;};return of(kernel)+of(user);};
    // The time allowed counts once this program has had the processor for as long: other programs may hold it back.
    auto awaitDone=[&](double timeout){const double from=clockSeconds(),had=processorSeconds();while(a.running && !waitedLongEnough(clockSeconds()-from,processorSeconds()-had,timeout)){pump();std::this_thread::sleep_for(std::chrono::milliseconds(5));}pump();check(!a.running,"worker completes without blocking the message pump");};
    auto click=[&](int id){SendMessageW(a.window,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),reinterpret_cast<LPARAM>(a.get(id)));};
    try {
        a.testing=true;
        SendMessageW(a.get(LANGUAGE), CB_SETCURSEL, 1, 0);
        a.applyLanguage();
        a.put(OUTPUT_BASE,root.wstring());
        auto c=defaults();check(configText(a.settings())==configText(c),"shipped GUI defaults");
        check(c.initialSeed==20261004&&loadConfig(a.exeDirectory/L"config.ini").initialSeed==c.initialSeed,"release GUI and shipped config use 20261004 seed");
        check(SendMessageW(a.get(URL_FORMAT),CB_GETCOUNT,0,0)==3 && a.urlFormat()==UrlFormat::Ishikawa,"three URL destinations, legacy default");
        check(IsWindowEnabled(a.get(START)) && !IsWindowEnabled(a.get(CANCEL)),"initial start/cancel button state");
        SetWindowTextW(a.inputs[2],L"18446744073709551616");click(START);check(!a.running && a.errors==1,"GUI rejects overflowing uint64 before starting");
        a.setSettings(c);SetWindowTextW(a.inputs[5],L"3");click(START);check(!a.running && a.errors==2,"GUI rejects extras exceeding chain capacity");a.setSettings(c);
        auto current=std::filesystem::current_path();
        SendMessageW(a.get(URL_FORMAT),CB_SETCURSEL,1,0);
        click(START);check(a.running && !IsWindowEnabled(a.get(START)) && IsWindowEnabled(a.get(CANCEL)) && !IsWindowEnabled(a.get(URL_FORMAT)) && !IsWindowEnabled(a.get(EXPORT_URLS)),"double start and format editing disabled");
        awaitDone(180);check(a.resultCode==0 && a.saved==100,"default 100 boards via GUI");
        check(std::filesystem::current_path()==current,"GUI keeps cwd and old history untouched");
        report<<"default_seconds="<<a.completedSeconds<<" outputs_per_second="<<100/a.completedSeconds<<" first_seconds="<<a.firstSeconds<<" fifth_seconds="<<a.fifthSeconds<<'\n';
        ShowWindow(a.window,SW_SHOWNOACTIVATE);UpdateWindow(a.window);pump();
        PaintProbe countProbe,stateProbe,barProbe;
        SetWindowSubclass(a.get(COUNT),probeProc,1,reinterpret_cast<DWORD_PTR>(&countProbe));SetWindowSubclass(a.get(STATE),probeProc,1,reinterpret_cast<DWORD_PTR>(&stateProbe));SetWindowSubclass(a.get(PROGRESS),probeProc,1,reinterpret_cast<DWORD_PTR>(&barProbe));
        auto idleText=text(a.get(COUNT)),idleState=text(a.get(STATE));int idleTicks=a.uiTicks;
        // WM_TIMER is coalesced. Keep the entire observation interval and wait for the events as well.
        const auto observe = [&](auto done) {
            using namespace std::chrono;
            const auto start = steady_clock::now();
            for (;;) {
                pump();
                const auto elapsed = duration_cast<milliseconds>(steady_clock::now() - start);
                if (done(elapsed) || elapsed >= seconds(20)) break;
                std::this_thread::sleep_for(milliseconds(5));
            }
        };
        observe([&](auto elapsed) { return idleObserved(elapsed, a.uiTicks - idleTicks); });
        for(int i=0;i<20;++i)a.metrics();
        bool unchanged=a.uiTicks-idleTicks>=15&&countProbe.textWrites==0&&countProbe.paints==0&&countProbe.erases==0&&stateProbe.textWrites==0&&stateProbe.paints==0&&stateProbe.erases==0&&barProbe.progressWrites==0;
        bool actualText=text(a.get(COUNT))==idleText&&text(a.get(STATE))==idleState&&idleText.starts_with(L"100 / 100件")&&SendMessageW(a.get(PROGRESS),PBM_GETPOS,0,0)==100;
        a.state=L"待機メッセージ変更テスト";a.metrics();bool changed=stateProbe.textWrites==1&&text(a.get(STATE))==a.state; a.state=idleState;a.metrics();
        RemoveWindowSubclass(a.get(COUNT),probeProc,1);RemoveWindowSubclass(a.get(STATE),probeProc,1);RemoveWindowSubclass(a.get(PROGRESS),probeProc,1);
        check(unchanged&&actualText,"completed count and status do not rewrite or repaint during idle timers or unchanged metrics");check(changed,"changed status message still updates immediately");
        auto firstRun=a.runDirectory;
        a.select(0);check(a.frame==0&&a.frames[0].board==boardFromBits(a.records[0].solution.field)&&a.frames[0].marked.size()==4&&a.frames[0].pair.size()==2,"selected board is before ignition, with trigger and last pair marked");a.snapshot(root/L"gui-19chain.bmp");
        click(NEXT);auto before=boardFromBits(a.records[0].solution.field);int removed=0;bool floating=false;for(int x=0;x<6;++x)for(int y=0;y<13;++y){if(!before.cells[x][y])continue;Cell cell=a.frames[a.frame].board.cells[x][y];if(!cell)++removed;else{check(cell==before.cells[x][y],"post-clear survivor keeps original cell");if(y&&!a.frames[a.frame].board.cells[x][y-1])floating=true;}}
        check(removed==4&&floating&&a.frames[a.frame].chain==1&&a.frames[a.frame].marked.empty()&&a.frames[a.frame].pair.empty(),"next shows erased holes before gravity without highlight");a.snapshot(root/L"gui-after-clear.bmp");click(NEXT);BitField dropped=a.records[0].solution.field;Wave firstWave;stepWave(dropped,firstWave);check(a.frames[a.frame].board==boardFromBits(dropped),"following next applies gravity");a.snapshot(root/L"gui-after-drop.bmp");click(IGNITE);check(a.frame==0,"ignition button returns to the board before firing");
        check(a.selectedUrl()==simulatorUrl(a.records[0].solution.field,UrlFormat::Park),"selected URL uses format selector");
        for(int format=0;format<3;++format){SendMessageW(a.get(URL_FORMAT),CB_SETCURSEL,format,0);SendMessageW(a.window,WM_COMMAND,MAKEWPARAM(URL_FORMAT,CBN_SELCHANGE),reinterpret_cast<LPARAM>(a.get(URL_FORMAT)));check(a.selectedUrl()==simulatorUrl(a.records[0].solution.field,UrlFormat(format)),"switch destination after generation");writeSimulatorUrls(root/(std::wstring(L"一覧-")+std::to_wstring(format)+L".txt"),a.records,UrlFormat(format));}
        check(SendMessageW(a.get(SPEED),CB_GETCOUNT,0,0)==3 && SendMessageW(a.get(SPEED),CB_GETCURSEL,0,0)==1,"playback speed selector initialized");
        click(NEXT);check(a.frame==1,"forward navigation");click(PREV);check(a.frame==0,"backward navigation");click(LAST);check(a.frame==int(a.frames.size())-1&&a.frames.size()==39,"19 chains are 1 + 2 x 19 frames");click(IGNITE);check(size_t(a.frame)==ignitionFrame(a.records[0].solution),"ignition navigation");check(text(a.get(IGNITE))==L"発火へ","one button returns to the firing board");
        SendMessageW(a.get(SPEED),CB_SETCURSEL,2,0);click(PLAY);check(a.playing,"playback starts");auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);while(a.playing && std::chrono::steady_clock::now()<deadline){pump();std::this_thread::sleep_for(std::chrono::milliseconds(5));}check(!a.playing && a.frames[a.frame].chain==19,"timer plays all 19 waves");
        for(int extra:{1,2}){SendMessageW(a.get(URL_FORMAT),CB_SETCURSEL,extra==1?2:0,0);c.targetSuccessCount=1;c.minExtraPieces=c.maxExtraPieces=extra;a.setSettings(c);click(START);awaitDone(30);check(a.resultCode==0 && a.saved==1,"77/78-cell GUI generation");a.select(int(a.records.size()-1));click(LAST);check(bitsFromBoard(a.frames[a.frame].board).count()==extra,"77/78-cell playback residual");}
        SendMessageW(a.get(URL_FORMAT),CB_SETCURSEL,2,0);
        c=defaults();c.targetSuccessCount=10000000;c.restarts=2000000000;c.threads=1;a.setSettings(c);click(START);
        const int ticksBefore = a.uiTicks;
        observe([&](auto elapsed) { return !a.running || searchObserved(elapsed, a.uiTicks - ticksBefore, a.saved); });
        check(a.running&&a.saved>=3,"partial results visible during search");check(a.uiTicks-ticksBefore>=10,"UI timers remain responsive during search");auto cancelTime=std::chrono::steady_clock::now();click(CANCEL);awaitDone(3);check(a.resultCode==3 && a.saved>=3,"cancel retains partial results");report<<"cancel_seconds="<<std::chrono::duration<double>(std::chrono::steady_clock::now()-cancelTime).count()<<'\n';
        c=defaults();c.targetChain=1;c.targetSuccessCount=2;c.initialSeed=UINT64_MAX;a.setSettings(c);click(START);awaitDone(5);check(a.resultCode==0 && a.saved==2,"restart after cancellation with uint64 maximum seed");a.select(int(a.records.size()-1));check(a.records.back().seed==UINT64_MAX,"display preserves seed precision");
        auto record=loadRecord(a.records.back().path);check(record.seed==UINT64_MAX,"saved result reopens and validates");
        c.targetSuccessCount=100;c.restarts=1;a.setSettings(c);click(START);awaitDone(5);check(a.resultCode==1 && a.saved==1,"exit code 1 keeps saved result");
        check(std::filesystem::exists(firstRun/L"board-100.jfchain"),"earlier run is not overwritten");
        for(const auto& r:a.records){auto loaded=loadRecord(r.path);check(loaded.solution.field==r.solution.field,"all displayed archives revalidate");}
        a.select(0);auto original=a.records[0].solution.field;click(EDIT_MODE);check(a.editing&&a.editor.board==boardFromBits(original),"edit generated board without changing verified record");check(text(a.get(IGNITE))==L"編集盤面へ","editor button caption");click(NEW_BOARD);
        RECT br;GetClientRect(a.board,&br);int cell=std::min((br.right-a.s(35))/6,(br.bottom-a.s(24))/13),left=(br.right-6*cell)/2+a.s(9),top=a.s(5);
        auto mouse=[&](UINT msg,int x,int y){SendMessageW(a.board,msg,0,MAKELPARAM(left+x*cell+cell/2,top+(12-y)*cell+cell/2));};
        for(int i=0;i<=Wall;++i){SendMessageW(a.get(PIECE_FIRST+i),BM_CLICK,0,0);check(a.selectedPiece==i,"image palette button selects its piece");}
        click(PIECE_FIRST+Wall);mouse(WM_LBUTTONDOWN,0,12);mouse(WM_LBUTTONUP,0,12);check(a.editor.board.cells[0][12]==Wall,"mouse editing includes row 13");click(UNDO);check(a.editor.board==Board{},"undo mouse stroke");click(REDO);check(a.editor.board.cells[0][12]==Wall,"redo mouse stroke");
        click(PIECE_FIRST+PointPiece);mouse(WM_LBUTTONDOWN,1,0);mouse(WM_MOUSEMOVE,2,0);mouse(WM_LBUTTONUP,2,0);check(a.editor.board.cells[1][0]==PointPiece&&a.editor.board.cells[2][0]==PointPiece,"drag paints multiple cells as one undo stroke");
        for(int format=0;format<3;++format){SendMessageW(a.get(URL_FORMAT),CB_SETCURSEL,format,0);SendMessageW(a.window,WM_COMMAND,MAKEWPARAM(URL_FORMAT,CBN_SELCHANGE),reinterpret_cast<LPARAM>(a.get(URL_FORMAT)));check(bool(IsWindowEnabled(a.get(COPY_URL)))==(format==2)&&bool(IsWindowEnabled(a.get(OPEN_URL)))==(format==2)&&bool(IsWindowEnabled(a.get(EXPORT_URLS)))==(format==2),"point piece blocks unsupported destination copy/open/save");}
        auto draft=a.editor.board;click(EDIT_MODE);check(!a.editing&&a.records[0].solution.field==original,"leaving editor preserves generated result");click(EDIT_MODE);check(a.editor.board==draft,"returning to editor preserves draft");
        mouse(WM_RBUTTONDOWN,1,0);mouse(WM_RBUTTONUP,1,0);check(a.editor.board.cells[1][0]==Empty,"right click erases");
        saveBoard(root/L"編集盤面😀.jfboard",a.editor.board);check(loadBoard(root/L"編集盤面😀.jfboard")==a.editor.board,"edited board saves and reopens with Unicode path");
        click(NEW_BOARD);click(PIECE_FIRST+Red);for(int x=0;x<4;++x){mouse(WM_LBUTTONDOWN,x,0);mouse(WM_LBUTTONUP,x,0);}click(PIECE_FIRST+Hard);mouse(WM_LBUTTONDOWN,0,1);mouse(WM_LBUTTONUP,0,1);click(NEXT);check(a.editing&&a.frames.back().chain==1&&a.frames[a.frame].board.cells[0][0]==Empty&&a.frames[a.frame].board.cells[0][1]==Garbage,"next automatically computes and displays post-clear board");for(auto& f:a.frames)check(f.marked.empty(),"editor playback has no pre-clear highlight frames");click(LAST);check(a.frames.back().board.cells[0][0]==Garbage&&a.frames.back().board.cells[0][1]==Empty,"editor playback shows hard converted then dropped");a.editorView();click(PLAY);check(a.playing&&a.frames.back().chain==1,"play automatically computes editor timeline");a.stopPlay();click(IGNITE);check(a.frame==0,"editor button returns to the edited board");
        click(PIECE_FIRST+Empty);mouse(WM_LBUTTONDOWN,3,0);mouse(WM_LBUTTONUP,3,0);check(a.editor.board.cells[3][0]==Empty,"eraser image selects left-click erase");click(UNDO);
        // Exercise real window resizing and compare its displayed pixels with a
        // complete repaint, rather than only inspecting an off-screen preview.
        ShowWindow(a.window,SW_SHOWNOACTIVATE);
        int resizeCase=0;
        for(auto [width,height]:std::initializer_list<std::pair<int,int>>{{1080,897},{1440,1040},{1160,940},{1080,897},{1144,951}}){
            RECT outer{0,0,a.s(width),a.s(height)};AdjustWindowRectExForDpi(&outer,WS_OVERLAPPEDWINDOW,FALSE,0,a.dpi);
            SetWindowPos(a.window,nullptr,0,0,outer.right-outer.left,outer.bottom-outer.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);UpdateWindow(a.window);
            const auto settle=[&]{auto settled=std::chrono::steady_clock::now()+std::chrono::milliseconds(300);while(std::chrono::steady_clock::now()<settled){pump();std::this_thread::sleep_for(std::chrono::milliseconds(5));}};
            settle();
            RECT footer,settings;GetWindowRect(a.get(5),&footer);GetWindowRect(a.get(OPEN_FOLDER),&settings);check(settings.bottom<footer.top,"minimum size keeps settings and footer apart");
            RECT client;GetClientRect(a.window,&client);for(auto [id,ctl]:a.controls)if(IsWindowVisible(ctl)){RECT box;GetWindowRect(ctl,&box);MapWindowPoints(nullptr,a.window,reinterpret_cast<POINT*>(&box),2);check(box.left>=0&&box.top>=0&&box.right<=client.right&&box.bottom<=client.bottom,"visible controls fit resized client");}
            auto actual=root/("resize-"+std::to_string(++resizeCase)+".bmp"),clean=root/L"resize-clean.bmp";a.snapshot(actual,true);
            RECT animation;GetWindowRect(a.get(PROGRESS),&animation);MapWindowPoints(nullptr,a.window,reinterpret_cast<POINT*>(&animation),2);
            // The native progress bar animates independently between captures;
            // exclude only its pixels, while comparing all text and controls.
            auto stablePixels=[&](const std::filesystem::path& path){std::ifstream in(path,std::ios::binary);std::string bytes(std::istreambuf_iterator<char>(in),{});size_t offset=sizeof(BITMAPFILEHEADER)+sizeof(BITMAPINFOHEADER);for(int y=animation.top;y<animation.bottom;++y){size_t first=offset+size_t(y*client.right+animation.left)*4,last=offset+size_t(y*client.right+animation.right)*4;std::fill(bytes.begin()+first,bytes.begin()+last,0);}return bytes;};const bool skipPixels=_wgetenv(L"JURAIC_SELFTEST_SKIP_PIXELS")!=nullptr;
            // Native button theme transitions (e.g. disabled to enabled) also animate: wait until two captures in a row are
            // alike. A trail the resize left does not go by itself, and differs from the clean repaint.
            for(const double from=clockSeconds();!skipPixels&&clockSeconds()-from<20;){const auto before=stablePixels(actual);settle();a.snapshot(actual,true);if(stablePixels(actual)==before)break;}
            RedrawWindow(a.window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN|RDW_UPDATENOW);a.snapshot(clean,true);
            if(skipPixels&&stablePixels(actual)!=stablePixels(clean)){report<<"SKIP resized live text and controls equal clean repaint without trails (screen capture not available)\n";}else check(stablePixels(actual)==stablePixels(clean),"resized live text and controls equal clean repaint without trails");
        }
        // The 10 x 18 field: generation, display, playback, the archive, no URL, and the editor.
        {const Board smallDraft=a.editor.board;click(EDIT_MODE);
         SendMessageW(a.get(FIELD_SIZE),CB_SETCURSEL,1,0);SendMessageW(a.window,WM_COMMAND,MAKEWPARAM(FIELD_SIZE,CBN_SELCHANGE),reinterpret_cast<LPARAM>(a.get(FIELD_SIZE)));
         c=defaults();c.fieldColumns=10;c.fieldRows=18;c.targetChain=47;c.targetSuccessCount=3;a.setSettings(c);
         check(text(a.get(CAPACITY))==L"余剰上限: 0個"&&text(a.labels[0])==L"連鎖数（1〜47）"&&configText(a.settings())==configText(c),"10 x 18: chain range, capacity and settings");
         click(START);awaitDone(300);check(a.resultCode==0&&a.saved==3,"10 x 18: three boards of 47 chains via GUI");
         check(!std::filesystem::exists(a.runDirectory/L"simulator_urls.txt")&&std::filesystem::exists(a.runDirectory/L"boards_10x18.txt"),"10 x 18 run keeps board codes, no URL list");
         a.select(int(a.records.size()-1));const Record wideRecord=a.records.back();
         check(wideRecord.wide&&a.frames.size()==1+2*47&&a.frames[0].board.width==10&&a.frames[0].board.height==19&&a.frames[0].marked.size()==4&&a.frames[0].pair.size()==2,"10 x 18 result shows 1 + 2 x 47 frames, trigger and last pair");
         check(!IsWindowEnabled(a.get(COPY_URL))&&!IsWindowEnabled(a.get(OPEN_URL)),"10 x 18 result has no URL");
         a.snapshot(root/L"gui-47chain.bmp");
         click(LAST);check(a.frames[a.frame].chain==47&&a.frames[a.frame].board==emptyBoard(true),"10 x 18 playback: 47 chains, all clear");click(IGNITE);
         auto reopened=loadRecord(wideRecord.path);check(reopened.wide&&reopened.wideSolution.field==wideRecord.wideSolution.field&&reopened.wideSolution.firePairs==wideRecord.wideSolution.firePairs,"10 x 18 archive reopens and validates");
         click(EDIT_MODE);click(CLONE_BOARD);check(a.editing&&a.editor.board==wideRecord.board(),"10 x 18 result opens in the editor");
         click(NEW_BOARD);check(a.editor.board==emptyBoard(true),"new 10 x 19 board");
         RECT br;GetClientRect(a.board,&br);int wcell=std::min((br.right-a.s(35))/10,(br.bottom-a.s(24))/19),wleft=(br.right-10*wcell)/2+a.s(9),wtop=a.s(5);
         click(PIECE_FIRST+Red);SendMessageW(a.board,WM_LBUTTONDOWN,0,MAKELPARAM(wleft+9*wcell+wcell/2,wtop+wcell/2));SendMessageW(a.board,WM_LBUTTONUP,0,MAKELPARAM(wleft+9*wcell+wcell/2,wtop+wcell/2));
         check(a.editor.board.cells[9][18]==Red,"mouse editing reaches the 10th column and the 19th row");
         Board w=emptyBoard(true);for(int x=6;x<10;++x){for(int y=0;y<18;++y)w.cells[x][y]=(x+y)%2?Blue:Green;w.cells[x][18]=Red;}
         a.editor.replace(w);a.editorView();click(LAST);check(a.frames.back().chain==0,"four in the 19th row do not clear");
         for(int x=6;x<10;++x)w.cells[x][17]=Yellow;
         a.editor.replace(w);a.editorView();click(LAST);check(a.frames.back().chain==2&&a.frames.back().board.cells[6][17]==Empty,"the 19th row falls into the 18th and clears");a.editorView();
         saveBoard(root/L"10x19.jfboard",a.editor.board);check(loadBoard(root/L"10x19.jfboard")==a.editor.board,"10 x 19 edited board saves and reopens");
         SendMessageW(a.get(FIELD_SIZE),CB_SETCURSEL,0,0);SendMessageW(a.window,WM_COMMAND,MAKEWPARAM(FIELD_SIZE,CBN_SELCHANGE),reinterpret_cast<LPARAM>(a.get(FIELD_SIZE)));
         check(text(a.labels[0])==L"連鎖数（1〜19）","back to 6 x 12");a.editor.replace(smallDraft);a.editorView();}
        a.snapshot(root/L"gui-editor.bmp");a.savedBoard=a.editor.board;click(EDIT_MODE);
        {Board unsaved=a.editor.board;unsaved.cells[0][0]=unsaved.cells[0][0]==Red?Green:Red;a.editor.replace(unsaved);}a.closeAnswer=IDNO;a.closeAsks=0; // (closed unsaved, "do not save": not asked again as the search ends)
        c=defaults();c.targetSuccessCount=10000000;c.restarts=2000000000;a.setSettings(c);click(START);SendMessageW(a.window,WM_CLOSE,0,0);awaitDone(3);check(!IsWindow(a.window),"window close cancels and joins worker");
        check(a.closeAsks==1,"an unsaved board left so as the window closed is asked about again when the search has ended");
        report<<"ALL GUI TESTS PASSED\n";return 0;
    }catch(const std::exception& e){report<<"ERROR "<<e.what()<<'\n';a.cancel=true;if(a.worker.joinable())a.worker.join();return 1;}
}
LRESULT CALLBACK boardProc(HWND h,UINT m,WPARAM w,LPARAM l){try{if(m==WM_PAINT){app->paintBoard(h);return 0;}if(m==WM_PRINTCLIENT){app->paintBoard(h,reinterpret_cast<HDC>(w));return 0;}if(m==WM_ERASEBKGND)return 1;
    if(m==WM_LBUTTONDOWN||m==WM_RBUTTONDOWN){app->beginStroke(GET_X_LPARAM(l),GET_Y_LPARAM(l),m==WM_RBUTTONDOWN);return 0;}
    if(m==WM_MOUSEMOVE&&app->stroking){app->drawCell(GET_X_LPARAM(l),GET_Y_LPARAM(l),app->strokePiece);return 0;}
    if(m==WM_LBUTTONUP||m==WM_RBUTTONUP||m==WM_CAPTURECHANGED||m==WM_CANCELMODE){app->endStroke();return 0;}
    }catch(const std::exception& e){app->error(e);}return DefWindowProcW(h,m,w,l);}
LRESULT CALLBACK windowProc(HWND h,UINT m,WPARAM w,LPARAM l){
    try{
        switch(m){
        case WM_CREATE:app->window=h;app->create();return 0;
        case WM_SIZE:if(w!=SIZE_MINIMIZED&&app->board)app->layout();return 0;
        case WM_GETMINMAXINFO:{auto p=reinterpret_cast<MINMAXINFO*>(l);RECT client{0,0,app->s(1080),app->s(897)};AdjustWindowRectExForDpi(&client,WS_OVERLAPPEDWINDOW,FALSE,0,app->dpi);p->ptMinTrackSize={client.right-client.left,client.bottom-client.top};return 0;}
        case WM_DRAWITEM:{auto item=reinterpret_cast<DRAWITEMSTRUCT*>(l);if(item->CtlID>=PIECE_FIRST&&item->CtlID<=PIECE_FIRST+Wall){app->paintPalette(*item);return TRUE;}break;}
        case WM_COMMAND:app->command(LOWORD(w),HIWORD(w));return 0;
        case WM_HSCROLL:if(reinterpret_cast<HWND>(l)==app->get(SLIDER))app->moveFrame(int(SendMessageW(app->get(SLIDER),TBM_GETPOS,0,0)));return 0;
        case PUMP:app->drain();return 0;
        case WM_TIMER:if(w==1){++app->uiTicks;app->drain();}else if(w==2){if(app->frame+1<int(app->frames.size())){++app->frame;app->showFrame();}else app->stopPlay();}return 0;
        case WM_CTLCOLORSTATIC:SetBkMode(reinterpret_cast<HDC>(w),OPAQUE);SetBkColor(reinterpret_cast<HDC>(w),RGB(245,247,250));SetTextColor(reinterpret_cast<HDC>(w),RGB(25,40,59));return reinterpret_cast<LRESULT>(app->background);
        case WM_CLOSE:app->endStroke();app->stopPlay();if(!app->confirmClose())return 0;if(app->running){app->closeAnswered=app->editor.board;app->closing=true;app->cancel=true;app->state=L"終了処理中: 部分成果を保存して閉じます。";app->updateEnabled();}else DestroyWindow(h);return 0;
        case WM_DESTROY:KillTimer(h,1);KillTimer(h,2);PostQuitMessage(0);return 0;
        }
    }catch(const std::exception& e){app->error(e);if(m==WM_CREATE)return -1;}
    return DefWindowProcW(h,m,w,l);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX ic{sizeof(ic),ICC_BAR_CLASSES|ICC_PROGRESS_CLASS};InitCommonControlsEx(&ic);
    App a;app=&a;WNDCLASSEXW wc{sizeof(wc)};wc.hInstance=instance;wc.lpfnWndProc=windowProc;wc.lpszClassName=L"JuraicFieldGeneratorGui";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=a.background;wc.hIcon=LoadIconW(nullptr,IDI_APPLICATION);RegisterClassExW(&wc);
    wc.lpfnWndProc=boardProc;wc.lpszClassName=L"JuraicFieldBoard";wc.hbrBackground=nullptr;RegisterClassExW(&wc);
    HWND h=CreateWindowExW(0,L"JuraicFieldGeneratorGui",L"Juraic Field 盤面ジェネレーター",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,1160,987,nullptr,nullptr,instance,nullptr);
    if(!h){CoUninitialize();return 2;}
    int argc;auto args=CommandLineToArgvW(GetCommandLineW(),&argc);
    if (args && argc == 3 && std::wstring(args[1]) == L"--language-preview") {
        a.testing = true;
        try {
            std::filesystem::path root = args[2];
            std::filesystem::create_directories(root);
            auto shot = [&](std::wstring name) {
                const auto settings = configText(a.settings());
                for (int lang : {1, 2, 1}) {
                    SendMessageW(a.get(LANGUAGE), CB_SETCURSEL, lang, 0);
                    a.command(LANGUAGE, CBN_SELCHANGE);
                    if (configText(a.settings()) != settings) throw std::runtime_error("Settings changed");
                    if (a.errors || (lang == 2) != ui::inEnglish()) throw std::runtime_error("Language switch failed");
                    if (a.selected >= 0 && !a.editing && !a.records[a.selected].wide &&
                        a.selectedUrl() != simulatorUrl(a.records[a.selected].board(), a.urlFormat()))
                        throw std::runtime_error("URL changed");
                    if (IsWindowVisible(h)) throw std::runtime_error("Visible preview");
                    a.snapshot(root / ((lang == 1 ? L"ja-" : L"en-") + name + L".bmp"));
                }
            };
            RECT rect{0, 0, a.s(1080), a.s(897)};
            AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, a.dpi);
            SetWindowPos(h, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                         SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER);
            shot(L"start");
            a.append(loadRecord("examples/sample-19chain.jfchain"));
            auto url = a.selectedUrl();
            shot(L"19");
            if (a.selectedUrl() != url) return 3;
            a.frame = 1;
            shot(L"clear");
            a.frame = 2;
            shot(L"drop");
            a.frame = int(a.frames.size() - 1);
            shot(L"end");
            a.editor.replace(loadBoard("examples/editor-demo.jfboard"));
            a.editorView();
            shot(L"editor");
            SendMessageW(a.get(URL_FORMAT), CB_SETCURSEL, 2, 0);
            a.frames = editorTimeline(a.editor.board);
            a.frame = int(a.frames.size() - 1);
            shot(L"simulation");
            a.toggleEditor();
            a.append(loadRecord("examples/sample-47chain.jfchain"));
            a.select(1);
            auto config = defaults();
            config.fieldColumns = 10;
            config.fieldRows = 18;
            config.targetChain = 47;
            a.setSettings(config);
            shot(L"47");
            a.editor.replace(a.frames[0].board);
            a.editorView();
            shot(L"wide-editor");
            a.state = L"探索中";
            a.running = true;
            a.progress = {1, 100000, 9, 47, 0, 100, "探索中"};
            shot(L"search");
            a.running = false;
            a.state = L"試行上限: 部分成果を保存しました。";
            shot(L"limit");
            a.state = L"色数は3〜5です。";
            shot(L"error");
        } catch (...) {
            return 2;
        }
        LocalFree(args);
        DestroyWindow(h);
        CoUninitialize();
        return 0;
    }
    if(args && argc==3 && std::wstring(args[1])==L"--self-test") {int code=selfTest(a,args[2]);LocalFree(args);if(IsWindow(h))DestroyWindow(h);CoUninitialize();return code;}
    if(args && argc==4 && std::wstring(args[1])==L"--preview") {try{a.append(loadRecord(args[3]));ShowWindow(h,SW_SHOWNOACTIVATE);UpdateWindow(h);a.snapshot(args[2]);}catch(const std::exception&){LocalFree(args);CoUninitialize();return 2;}LocalFree(args);DestroyWindow(h);CoUninitialize();return 0;}
    if(args && argc==4 && std::wstring(args[1])==L"--preview-board") {try{a.editor.replace(loadBoard(args[3]));a.savedBoard=a.editor.board;a.editorView();ShowWindow(h,SW_SHOWNOACTIVATE);UpdateWindow(h);a.snapshot(args[2]);}catch(const std::exception&){LocalFree(args);DestroyWindow(h);CoUninitialize();return 2;}LocalFree(args);DestroyWindow(h);CoUninitialize();return 0;}
    ShowWindow(h,show);UpdateWindow(h);
    // Opening a .jfchain from the command line is read-only and fully revalidated.
    if(args && argc==2)try{std::filesystem::path p=args[1];if(p.extension()==L".jfboard"){a.editor.replace(loadBoard(p));a.savedBoard=a.editor.board;a.editorView();}else a.append(loadRecord(p));}catch(const std::exception& e){a.error(e);}if(args)LocalFree(args);
    MSG msg;
    while(GetMessageW(&msg,nullptr,0,0)>0){
        if(msg.message==WM_KEYDOWN && (msg.hwnd==h || IsChild(h,msg.hwnd))){
            wchar_t cls[64];GetClassNameW(GetFocus(),cls,64);bool editing=wcscmp(cls,L"Edit")==0 || wcscmp(cls,L"ComboBox")==0;
            int focusId=GetDlgCtrlID(GetFocus());bool palette=focusId>=PIECE_FIRST&&focusId<=PIECE_FIRST+Wall;
            if(!editing && !palette && (a.selected>=0||a.editing)){int id=msg.wParam==VK_UP?PREV:msg.wParam=='F'?NEXT:msg.wParam==VK_SPACE?PLAY:0;if(a.editing&&(GetKeyState(VK_CONTROL)&0x8000))id=msg.wParam=='Z'?UNDO:msg.wParam=='Y'?REDO:0;if(id){a.command(id,BN_CLICKED);continue;}}
        }
        if(!IsDialogMessageW(h,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    }
    CoUninitialize();return 0;
}
