#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

constexpr int kTabHeight = 34;
constexpr int kStatusHeight = 24;
constexpr UINT kFindMessage = WM_APP + 10;

void FatalWin32(std::wstring_view step) {
    const DWORD error = GetLastError();
    wchar_t* message = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<LPWSTR>(&message), 0, nullptr);
    std::wstring text(step);
    text += L" failed. GetLastError=" + std::to_wstring(error);
    if (message) {
        text += L"\n";
        text += message;
        LocalFree(message);
    }
    std::wofstream log(L"Note-startup.log", std::ios::app);
    if (log) {
        log << text << L"\n";
        log.flush();
        log.close();
    }
    MessageBoxW(nullptr, text.c_str(), L"Note startup error", MB_ICONERROR | MB_OK);
}

enum Command : UINT {
    ID_FILE_NEW = 1001,
    ID_FILE_OPEN,
    ID_FILE_SAVE,
    ID_FILE_SAVE_AS,
    ID_FILE_CLOSE,
    ID_FILE_EXIT,
    ID_EDIT_UNDO,
    ID_EDIT_REDO,
    ID_EDIT_CUT,
    ID_EDIT_COPY,
    ID_EDIT_PASTE,
    ID_EDIT_SELECT_ALL,
    ID_EDIT_FIND,
    ID_EDIT_REPLACE,
    ID_VIEW_TOGGLE_LANGUAGE,
};

enum class Language {
    Plain,
    Cpp,
    Java,
    Kotlin,
    Html,
    Json,
};

enum class UiLanguage {
    Zh,
    En,
};

struct Theme {
    COLORREF background = RGB(40, 44, 52);
    COLORREF foreground = RGB(171, 178, 191);
    COLORREF selection = RGB(62, 68, 81);
    COLORREF currentLine = RGB(44, 49, 58);
    COLORREF lineNumber = RGB(92, 99, 112);
    COLORREF keyword = RGB(198, 120, 221);
    COLORREF type = RGB(97, 175, 239);
    COLORREF string = RGB(152, 195, 121);
    COLORREF comment = RGB(92, 99, 112);
    COLORREF number = RGB(209, 154, 102);
    COLORREF operatorColor = RGB(86, 182, 194);
    COLORREF tag = RGB(224, 108, 117);
};

struct TextSpan {
    long start = 0;
    long end = 0;
    COLORREF color = RGB(255, 255, 255);
    bool bold = false;
    bool italic = false;
};

struct Document {
    HWND edit = nullptr;
    std::wstring path;
    std::wstring title = L"Untitled";
    Language language = Language::Plain;
    bool modified = false;
};

std::wstring ToWide(std::string_view value) {
    if (value.empty()) {
        return {};
    }
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (needed <= 0) {
        needed = MultiByteToWideChar(CP_ACP, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
        std::wstring fallback(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(CP_ACP, 0, value.data(), static_cast<int>(value.size()), fallback.data(), needed);
        return fallback;
    }
    std::wstring result(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), needed);
    return result;
}

std::string ToUtf8(std::wstring_view value) {
    if (value.empty()) {
        return {};
    }
    int needed = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), needed, nullptr, nullptr);
    return result;
}

std::wstring BaseName(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

std::wstring ExtensionOf(const std::wstring& path) {
    std::wstring name = Lower(BaseName(path));
    const size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos ? L"" : name.substr(dot);
}

Language DetectLanguage(const std::wstring& path) {
    const std::wstring ext = ExtensionOf(path);
    if (ext == L".c" || ext == L".h" || ext == L".cc" || ext == L".cpp" || ext == L".hpp" || ext == L".cxx" || ext == L".hxx") {
        return Language::Cpp;
    }
    if (ext == L".java") {
        return Language::Java;
    }
    if (ext == L".kt" || ext == L".kts") {
        return Language::Kotlin;
    }
    if (ext == L".html" || ext == L".htm") {
        return Language::Html;
    }
    if (ext == L".json") {
        return Language::Json;
    }
    return Language::Plain;
}

std::wstring LanguageName(Language language) {
    switch (language) {
    case Language::Cpp:
        return L"C/C++";
    case Language::Java:
        return L"Java";
    case Language::Kotlin:
        return L"Kotlin";
    case Language::Html:
        return L"HTML";
    case Language::Json:
        return L"JSON";
    default:
        return L"Plain Text";
    }
}

bool IsIdentStart(wchar_t ch) {
    return ch == L'_' || std::iswalpha(ch) != 0;
}

bool IsIdent(wchar_t ch) {
    return ch == L'_' || std::iswalnum(ch) != 0;
}

bool IsDigit(wchar_t ch) {
    return ch >= L'0' && ch <= L'9';
}

bool IsOperator(wchar_t ch) {
    constexpr std::wstring_view ops = L"+-*/%=!<>|&^~?:.;,(){}[]";
    return ops.find(ch) != std::wstring_view::npos;
}

void AddSpan(std::vector<TextSpan>& spans, size_t start, size_t end, COLORREF color, bool bold = false, bool italic = false) {
    if (end > start) {
        spans.push_back({static_cast<long>(start), static_cast<long>(end), color, bold, italic});
    }
}

std::unordered_set<std::wstring> CLikeKeywords(Language language) {
    std::unordered_set<std::wstring> words = {
        L"auto", L"break", L"case", L"catch", L"class", L"const", L"constexpr", L"continue", L"default", L"delete",
        L"do", L"else", L"enum", L"explicit", L"export", L"extern", L"false", L"for", L"friend", L"goto",
        L"if", L"inline", L"namespace", L"new", L"nullptr", L"operator", L"private", L"protected", L"public",
        L"return", L"sizeof", L"static", L"struct", L"switch", L"template", L"this", L"throw", L"true", L"try",
        L"typedef", L"typename", L"union", L"using", L"virtual", L"volatile", L"while", L"import", L"package",
        L"interface", L"extends", L"implements", L"final", L"abstract", L"throws", L"synchronized", L"var", L"val",
        L"fun", L"object", L"when", L"is", L"in", L"as", L"by", L"companion", L"data", L"sealed"
    };
    if (language == Language::Java || language == Language::Kotlin) {
        words.insert({L"null", L"super", L"override", L"open", L"internal"});
    }
    return words;
}

std::unordered_set<std::wstring> TypeKeywords() {
    return {
        L"bool", L"boolean", L"byte", L"char", L"double", L"float", L"int", L"long", L"short", L"signed", L"unsigned",
        L"void", L"wchar_t", L"size_t", L"string", L"String", L"Integer", L"Long", L"Double", L"Float", L"Boolean",
        L"Unit", L"Any", L"Nothing"
    };
}

std::vector<TextSpan> HighlightCLike(std::wstring_view text, Language language, const Theme& theme) {
    const auto keywords = CLikeKeywords(language);
    const auto types = TypeKeywords();
    std::vector<TextSpan> spans;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == L'/' && i + 1 < text.size() && text[i + 1] == L'/') {
            const size_t start = i;
            i += 2;
            while (i < text.size() && text[i] != L'\n') {
                ++i;
            }
            AddSpan(spans, start, i, theme.comment, false, true);
            continue;
        }
        if (text[i] == L'/' && i + 1 < text.size() && text[i + 1] == L'*') {
            const size_t start = i;
            i += 2;
            while (i + 1 < text.size() && !(text[i] == L'*' && text[i + 1] == L'/')) {
                ++i;
            }
            i = std::min(text.size(), i + 2);
            AddSpan(spans, start, i, theme.comment, false, true);
            continue;
        }
        if (text[i] == L'"' || text[i] == L'\'') {
            const wchar_t quote = text[i];
            const size_t start = i++;
            bool escaped = false;
            while (i < text.size()) {
                const wchar_t ch = text[i++];
                if (escaped) {
                    escaped = false;
                } else if (ch == L'\\') {
                    escaped = true;
                } else if (ch == quote) {
                    break;
                }
            }
            AddSpan(spans, start, i, theme.string);
            continue;
        }
        if (IsDigit(text[i])) {
            const size_t start = i++;
            while (i < text.size() && (IsDigit(text[i]) || text[i] == L'.' || text[i] == L'x' || text[i] == L'X' || (text[i] >= L'a' && text[i] <= L'f') || (text[i] >= L'A' && text[i] <= L'F'))) {
                ++i;
            }
            AddSpan(spans, start, i, theme.number);
            continue;
        }
        if (IsIdentStart(text[i])) {
            const size_t start = i++;
            while (i < text.size() && IsIdent(text[i])) {
                ++i;
            }
            std::wstring word(text.substr(start, i - start));
            if (keywords.contains(word)) {
                AddSpan(spans, start, i, theme.keyword, true);
            } else if (types.contains(word)) {
                AddSpan(spans, start, i, theme.type);
            }
            continue;
        }
        if (IsOperator(text[i])) {
            AddSpan(spans, i, i + 1, theme.operatorColor);
        }
        ++i;
    }
    return spans;
}

std::vector<TextSpan> HighlightJson(std::wstring_view text, const Theme& theme) {
    std::vector<TextSpan> spans;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == L'"') {
            const size_t start = i++;
            bool escaped = false;
            while (i < text.size()) {
                const wchar_t ch = text[i++];
                if (escaped) {
                    escaped = false;
                } else if (ch == L'\\') {
                    escaped = true;
                } else if (ch == L'"') {
                    break;
                }
            }
            size_t probe = i;
            while (probe < text.size() && std::iswspace(text[probe])) {
                ++probe;
            }
            AddSpan(spans, start, i, probe < text.size() && text[probe] == L':' ? theme.tag : theme.string, probe < text.size() && text[probe] == L':');
            continue;
        }
        if (IsDigit(text[i]) || text[i] == L'-') {
            const size_t start = i++;
            while (i < text.size() && (IsDigit(text[i]) || text[i] == L'.' || text[i] == L'e' || text[i] == L'E' || text[i] == L'+' || text[i] == L'-')) {
                ++i;
            }
            AddSpan(spans, start, i, theme.number);
            continue;
        }
        if (IsIdentStart(text[i])) {
            const size_t start = i++;
            while (i < text.size() && IsIdent(text[i])) {
                ++i;
            }
            std::wstring word(text.substr(start, i - start));
            if (word == L"true" || word == L"false" || word == L"null") {
                AddSpan(spans, start, i, theme.keyword, true);
            }
            continue;
        }
        if (IsOperator(text[i])) {
            AddSpan(spans, i, i + 1, theme.operatorColor);
        }
        ++i;
    }
    return spans;
}

std::vector<TextSpan> HighlightHtml(std::wstring_view text, const Theme& theme) {
    std::vector<TextSpan> spans;
    size_t i = 0;
    while (i < text.size()) {
        if (i + 3 < text.size() && text.substr(i, 4) == L"<!--") {
            const size_t start = i;
            i += 4;
            while (i + 2 < text.size() && text.substr(i, 3) != L"-->") {
                ++i;
            }
            i = std::min(text.size(), i + 3);
            AddSpan(spans, start, i, theme.comment, false, true);
            continue;
        }
        if (text[i] == L'<') {
            const size_t tagStart = i++;
            AddSpan(spans, tagStart, tagStart + 1, theme.operatorColor);
            if (i < text.size() && text[i] == L'/') {
                AddSpan(spans, i, i + 1, theme.operatorColor);
                ++i;
            }
            const size_t nameStart = i;
            while (i < text.size() && (IsIdent(text[i]) || text[i] == L'-' || text[i] == L':')) {
                ++i;
            }
            AddSpan(spans, nameStart, i, theme.tag, true);
            while (i < text.size() && text[i] != L'>') {
                if (IsIdentStart(text[i])) {
                    const size_t attrStart = i++;
                    while (i < text.size() && (IsIdent(text[i]) || text[i] == L'-' || text[i] == L':')) {
                        ++i;
                    }
                    AddSpan(spans, attrStart, i, theme.type);
                } else if (text[i] == L'"' || text[i] == L'\'') {
                    const wchar_t quote = text[i];
                    const size_t start = i++;
                    while (i < text.size() && text[i++] != quote) {}
                    AddSpan(spans, start, i, theme.string);
                } else {
                    if (IsOperator(text[i])) {
                        AddSpan(spans, i, i + 1, theme.operatorColor);
                    }
                    ++i;
                }
            }
            if (i < text.size()) {
                AddSpan(spans, i, i + 1, theme.operatorColor);
                ++i;
            }
            continue;
        }
        ++i;
    }
    return spans;
}

class App {
public:
    int Run(HINSTANCE instance, int show);

private:
    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND tabs_ = nullptr;
    HWND status_ = nullptr;
    HFONT uiFont_ = nullptr;
    HFONT editorFont_ = nullptr;
    Theme theme_;
    UiLanguage uiLanguage_ = UiLanguage::Zh;
    std::vector<Document> documents_;
    int activeIndex_ = -1;
    UINT findMsg_ = 0;
    FINDREPLACEW findReplace_ = {};
    HWND findDialog_ = nullptr;
    std::array<wchar_t, 256> findBuffer_ = {};
    std::array<wchar_t, 256> replaceBuffer_ = {};
    bool applyingStyle_ = false;
    bool closing_ = false;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    void CreateMainWindow(int show);
    void CreateMenus();
    void CreateControls();
    void Layout();
    void ApplyUiTheme();
    HWND CreateEditor();
    void NewDocument();
    bool OpenDocument(const std::wstring& path);
    bool SaveDocument(int index);
    bool SaveDocumentAs(int index);
    bool CloseDocument(int index);
    void ActivateDocument(int index);
    void UpdateTabTitle(int index);
    void UpdateStatus();
    void ApplyEditorTheme(HWND edit);
    void ApplySyntax(Document& doc);
    void MarkModified(HWND edit);
    void ShowOpenDialog();
    void ShowSaveDialog();
    void ShowFindDialog(bool replace);
    void HandleFindReplace(LPARAM lp);
    void FindNext(const std::wstring& needle, bool matchCase);
    void ReplaceCurrent(const std::wstring& needle, const std::wstring& replacement, bool matchCase);
    std::wstring TextOf(HWND edit) const;
    void SetText(HWND edit, const std::wstring& text);
    std::wstring T(std::wstring_view key) const;
};

App* g_app = nullptr;

std::wstring App::T(std::wstring_view key) const {
    struct Entry {
        std::wstring_view key;
        std::wstring_view zh;
        std::wstring_view en;
    };
    static constexpr Entry entries[] = {
        {L"app", L"Note", L"Note"},
        {L"file", L"文件(&F)", L"&File"},
        {L"new", L"新建(&N)\tCtrl+N", L"&New\tCtrl+N"},
        {L"open", L"打开(&O)...\tCtrl+O", L"&Open...\tCtrl+O"},
        {L"save", L"保存(&S)\tCtrl+S", L"&Save\tCtrl+S"},
        {L"save_as", L"另存为(&A)...", L"Save &As..."},
        {L"close", L"关闭标签(&W)\tCtrl+W", L"&Close Tab\tCtrl+W"},
        {L"exit", L"退出(&X)", L"E&xit"},
        {L"edit", L"编辑(&E)", L"&Edit"},
        {L"undo", L"撤销(&U)\tCtrl+Z", L"&Undo\tCtrl+Z"},
        {L"redo", L"重做(&R)\tCtrl+Y", L"&Redo\tCtrl+Y"},
        {L"cut", L"剪切(&T)\tCtrl+X", L"Cu&t\tCtrl+X"},
        {L"copy", L"复制(&C)\tCtrl+C", L"&Copy\tCtrl+C"},
        {L"paste", L"粘贴(&P)\tCtrl+V", L"&Paste\tCtrl+V"},
        {L"select_all", L"全选(&A)\tCtrl+A", L"Select &All\tCtrl+A"},
        {L"find", L"查找(&F)...\tCtrl+F", L"&Find...\tCtrl+F"},
        {L"replace", L"替换(&R)...\tCtrl+H", L"&Replace...\tCtrl+H"},
        {L"view", L"视图(&V)", L"&View"},
        {L"toggle_language", L"切换界面语言", L"Toggle UI Language"},
        {L"untitled", L"未命名", L"Untitled"},
        {L"modified", L"已修改", L"Modified"},
        {L"ready", L"就绪", L"Ready"},
        {L"save_changes", L"文件已修改，是否保存？", L"This file has been modified. Save changes?"},
        {L"error_open", L"无法打开文件。", L"Unable to open file."},
        {L"error_save", L"无法保存文件。", L"Unable to save file."},
    };
    for (const Entry& entry : entries) {
        if (entry.key == key) {
            return std::wstring(uiLanguage_ == UiLanguage::Zh ? entry.zh : entry.en);
        }
    }
    return std::wstring(key);
}

int App::Run(HINSTANCE instance, int show) {
    instance_ = instance;
    g_app = this;
    LoadLibraryW(L"Msftedit.dll");
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_TAB_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    findMsg_ = RegisterWindowMessageW(FINDMSGSTRINGW);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CreateMainWindow(show);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (findDialog_ && IsDialogMessageW(findDialog_, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK App::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        auto* app = reinterpret_cast<App*>(cs->lpCreateParams);
        app->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return app ? app->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK App::EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto* app = reinterpret_cast<App*>(ref);
    if (msg == WM_SETFOCUS) {
        for (int i = 0; i < static_cast<int>(app->documents_.size()); ++i) {
            if (app->documents_[i].edit == hwnd && app->activeIndex_ != i) {
                app->ActivateDocument(i);
                break;
            }
        }
    }
    if (msg == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        UINT command = 0;
        switch (wp) {
        case 'N':
            command = ID_FILE_NEW;
            break;
        case 'O':
            command = ID_FILE_OPEN;
            break;
        case 'S':
            command = shift ? ID_FILE_SAVE_AS : ID_FILE_SAVE;
            break;
        case 'W':
            command = ID_FILE_CLOSE;
            break;
        case 'F':
            command = ID_EDIT_FIND;
            break;
        case 'H':
            command = ID_EDIT_REPLACE;
            break;
        case 'Y':
            command = ID_EDIT_REDO;
            break;
        case 'A':
            command = ID_EDIT_SELECT_ALL;
            break;
        default:
            break;
        }
        if (command != 0) {
            SendMessageW(app->hwnd_, WM_COMMAND, command, 0);
            return 0;
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void App::CreateMainWindow(int show) {
    WNDCLASSW wc{};
    wc.hInstance = instance_;
    wc.lpfnWndProc = App::WndProc;
    wc.lpszClassName = L"NoteEditorWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = CreateSolidBrush(theme_.background);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        FatalWin32(L"RegisterClassW");
        PostQuitMessage(1);
        return;
    }

    hwnd_ = CreateWindowExW(
        0, wc.lpszClassName, T(L"app").c_str(), WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1100, 760,
        nullptr, nullptr, instance_, this);
    if (!hwnd_) {
        FatalWin32(L"CreateWindowExW(main window)");
        PostQuitMessage(1);
        return;
    }
    CreateMenus();
    CreateControls();
    NewDocument();
    ShowWindow(hwnd_, show);
    UpdateWindow(hwnd_);
}

void App::CreateMenus() {
    HMENU main = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, ID_FILE_NEW, T(L"new").c_str());
    AppendMenuW(file, MF_STRING, ID_FILE_OPEN, T(L"open").c_str());
    AppendMenuW(file, MF_STRING, ID_FILE_SAVE, T(L"save").c_str());
    AppendMenuW(file, MF_STRING, ID_FILE_SAVE_AS, T(L"save_as").c_str());
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, ID_FILE_CLOSE, T(L"close").c_str());
    AppendMenuW(file, MF_STRING, ID_FILE_EXIT, T(L"exit").c_str());
    AppendMenuW(main, MF_POPUP, reinterpret_cast<UINT_PTR>(file), T(L"file").c_str());

    HMENU edit = CreatePopupMenu();
    AppendMenuW(edit, MF_STRING, ID_EDIT_UNDO, T(L"undo").c_str());
    AppendMenuW(edit, MF_STRING, ID_EDIT_REDO, T(L"redo").c_str());
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, ID_EDIT_CUT, T(L"cut").c_str());
    AppendMenuW(edit, MF_STRING, ID_EDIT_COPY, T(L"copy").c_str());
    AppendMenuW(edit, MF_STRING, ID_EDIT_PASTE, T(L"paste").c_str());
    AppendMenuW(edit, MF_STRING, ID_EDIT_SELECT_ALL, T(L"select_all").c_str());
    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(edit, MF_STRING, ID_EDIT_FIND, T(L"find").c_str());
    AppendMenuW(edit, MF_STRING, ID_EDIT_REPLACE, T(L"replace").c_str());
    AppendMenuW(main, MF_POPUP, reinterpret_cast<UINT_PTR>(edit), T(L"edit").c_str());

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, ID_VIEW_TOGGLE_LANGUAGE, T(L"toggle_language").c_str());
    AppendMenuW(main, MF_POPUP, reinterpret_cast<UINT_PTR>(view), T(L"view").c_str());

    SetMenu(hwnd_, main);
}

void App::CreateControls() {
    uiFont_ = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    editorFont_ = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Cascadia Mono");

    tabs_ = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
    status_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
    if (!tabs_ || !status_) {
        FatalWin32(L"CreateControls");
        PostQuitMessage(1);
        return;
    }
    SendMessageW(tabs_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    SendMessageW(status_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    ApplyUiTheme();
}

void App::ApplyUiTheme() {
    SendMessageW(tabs_, WM_SETREDRAW, FALSE, 0);
    SendMessageW(tabs_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(tabs_, nullptr, TRUE);
    InvalidateRect(status_, nullptr, TRUE);
}

HWND App::CreateEditor() {
    HWND edit = CreateWindowExW(0, MSFTEDIT_CLASS, L"",
        WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_WANTRETURN | ES_NOHIDESEL | ES_AUTOHSCROLL | ES_AUTOVSCROLL,
        0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
    if (!edit) {
        FatalWin32(L"CreateWindowExW(editor)");
        return nullptr;
    }
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(editorFont_), TRUE);
    SendMessageW(edit, EM_SETBKGNDCOLOR, 0, theme_.background);
    SendMessageW(edit, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE);
    SendMessageW(edit, EM_SETLIMITTEXT, 0, 0);
    SetWindowSubclass(edit, App::EditProc, 1, reinterpret_cast<DWORD_PTR>(this));
    ApplyEditorTheme(edit);
    return edit;
}

void App::ApplyEditorTheme(HWND edit) {
    CHARRANGE saved{};
    SendMessageW(edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&saved));
    SendMessageW(edit, WM_SETREDRAW, FALSE, 0);
    SendMessageW(edit, EM_SETBKGNDCOLOR, 0, theme_.background);
    SendMessageW(edit, EM_SETSEL, 0, -1);
    CHARFORMAT2W fmt{};
    fmt.cbSize = sizeof(fmt);
    fmt.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_FACE | CFM_SIZE;
    fmt.crTextColor = theme_.foreground;
    fmt.crBackColor = theme_.background;
    fmt.yHeight = 210;
    wcscpy_s(fmt.szFaceName, L"Cascadia Mono");
    SendMessageW(edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&fmt));
    SendMessageW(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&saved));
    SendMessageW(edit, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(edit, nullptr, TRUE);
}

void App::Layout() {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    MoveWindow(tabs_, 0, 0, rc.right, kTabHeight, TRUE);
    MoveWindow(status_, 0, rc.bottom - kStatusHeight, rc.right, kStatusHeight, TRUE);
    for (Document& doc : documents_) {
        MoveWindow(doc.edit, 0, kTabHeight, rc.right, std::max<LONG>(0, rc.bottom - kTabHeight - kStatusHeight), TRUE);
    }
}

void App::NewDocument() {
    Document doc;
    doc.edit = CreateEditor();
    if (!doc.edit) {
        return;
    }
    doc.title = T(L"untitled");
    doc.language = Language::Plain;
    documents_.push_back(doc);
    TCITEMW item{};
    item.mask = TCIF_TEXT;
    item.pszText = documents_.back().title.data();
    TabCtrl_InsertItem(tabs_, static_cast<int>(documents_.size() - 1), &item);
    ActivateDocument(static_cast<int>(documents_.size() - 1));
    Layout();
}

bool App::OpenDocument(const std::wstring& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        MessageBoxW(hwnd_, T(L"error_open").c_str(), T(L"app").c_str(), MB_ICONERROR);
        return false;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    std::string bytes = buffer.str();
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF && static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }

    Document doc;
    doc.edit = CreateEditor();
    if (!doc.edit) {
        return false;
    }
    doc.path = path;
    doc.title = BaseName(path);
    doc.language = DetectLanguage(path);
    documents_.push_back(doc);
    SetText(documents_.back().edit, ToWide(bytes));
    documents_.back().modified = false;

    TCITEMW item{};
    item.mask = TCIF_TEXT;
    item.pszText = documents_.back().title.data();
    TabCtrl_InsertItem(tabs_, static_cast<int>(documents_.size() - 1), &item);
    ActivateDocument(static_cast<int>(documents_.size() - 1));
    ApplySyntax(documents_.back());
    return true;
}

bool App::SaveDocument(int index) {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return false;
    }
    if (documents_[index].path.empty()) {
        return SaveDocumentAs(index);
    }
    std::ofstream file(documents_[index].path, std::ios::binary | std::ios::trunc);
    if (!file) {
        MessageBoxW(hwnd_, T(L"error_save").c_str(), T(L"app").c_str(), MB_ICONERROR);
        return false;
    }
    const std::string bytes = ToUtf8(TextOf(documents_[index].edit));
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    documents_[index].modified = false;
    UpdateTabTitle(index);
    UpdateStatus();
    return true;
}

bool App::SaveDocumentAs(int index) {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return false;
    }
    OPENFILENAMEW ofn{};
    std::array<wchar_t, MAX_PATH> path{};
    static constexpr wchar_t zhFilter[] = L"文本文件\0*.txt\0所有文件\0*.*\0";
    static constexpr wchar_t enFilter[] = L"Text files\0*.txt\0All files\0*.*\0";
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = uiLanguage_ == UiLanguage::Zh ? zhFilter : enFilter;
    ofn.lpstrFile = path.data();
    ofn.nMaxFile = static_cast<DWORD>(path.size());
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) {
        return false;
    }
    documents_[index].path = path.data();
    documents_[index].title = BaseName(documents_[index].path);
    documents_[index].language = DetectLanguage(documents_[index].path);
    ApplySyntax(documents_[index]);
    return SaveDocument(index);
}

bool App::CloseDocument(int index) {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return false;
    }
    if (documents_[index].modified) {
        const int result = MessageBoxW(hwnd_, T(L"save_changes").c_str(), documents_[index].title.c_str(), MB_YESNOCANCEL | MB_ICONQUESTION);
        if (result == IDCANCEL) {
            return false;
        }
        if (result == IDYES && !SaveDocument(index)) {
            return false;
        }
    }
    DestroyWindow(documents_[index].edit);
    documents_.erase(documents_.begin() + index);
    TabCtrl_DeleteItem(tabs_, index);
    if (documents_.empty() && !closing_) {
        activeIndex_ = -1;
        NewDocument();
    } else if (!documents_.empty()) {
        ActivateDocument(std::min(index, static_cast<int>(documents_.size() - 1)));
    }
    return true;
}

void App::ActivateDocument(int index) {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return;
    }
    activeIndex_ = index;
    for (int i = 0; i < static_cast<int>(documents_.size()); ++i) {
        ShowWindow(documents_[i].edit, i == index ? SW_SHOW : SW_HIDE);
    }
    TabCtrl_SetCurSel(tabs_, index);
    SetFocus(documents_[index].edit);
    Layout();
    UpdateStatus();
}

void App::UpdateTabTitle(int index) {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return;
    }
    std::wstring text = documents_[index].title + (documents_[index].modified ? L" *" : L"");
    TCITEMW item{};
    item.mask = TCIF_TEXT;
    item.pszText = text.data();
    TabCtrl_SetItem(tabs_, index, &item);
}

void App::UpdateStatus() {
    if (activeIndex_ < 0 || activeIndex_ >= static_cast<int>(documents_.size())) {
        SetWindowTextW(status_, T(L"ready").c_str());
        return;
    }
    CHARRANGE range{};
    SendMessageW(documents_[activeIndex_].edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
    const LRESULT line = SendMessageW(documents_[activeIndex_].edit, EM_EXLINEFROMCHAR, 0, range.cpMin);
    const LRESULT lineStart = SendMessageW(documents_[activeIndex_].edit, EM_LINEINDEX, static_cast<WPARAM>(line), 0);
    std::wstring status = L"  " + LanguageName(documents_[activeIndex_].language) + L"  |  Ln " + std::to_wstring(line + 1) + L", Col " + std::to_wstring(range.cpMin - lineStart + 1);
    if (documents_[activeIndex_].modified) {
        status += L"  |  " + T(L"modified");
    }
    SetWindowTextW(status_, status.c_str());
}

void App::ApplySyntax(Document& doc) {
    if (applyingStyle_) {
        return;
    }
    applyingStyle_ = true;
    const std::wstring text = TextOf(doc.edit);
    std::vector<TextSpan> spans;
    switch (doc.language) {
    case Language::Cpp:
    case Language::Java:
    case Language::Kotlin:
        spans = HighlightCLike(text, doc.language, theme_);
        break;
    case Language::Html:
        spans = HighlightHtml(text, theme_);
        break;
    case Language::Json:
        spans = HighlightJson(text, theme_);
        break;
    default:
        break;
    }

    CHARRANGE saved{};
    SendMessageW(doc.edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&saved));
    const LPARAM oldMask = SendMessageW(doc.edit, EM_SETEVENTMASK, 0, 0);
    SendMessageW(doc.edit, WM_SETREDRAW, FALSE, 0);
    SendMessageW(doc.edit, EM_SETSEL, 0, -1);
    CHARFORMAT2W base{};
    base.cbSize = sizeof(base);
    base.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD | CFM_ITALIC | CFM_FACE | CFM_SIZE;
    base.dwEffects = 0;
    base.crTextColor = theme_.foreground;
    base.crBackColor = theme_.background;
    base.yHeight = 210;
    wcscpy_s(base.szFaceName, L"Cascadia Mono");
    SendMessageW(doc.edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&base));

    for (const TextSpan& span : spans) {
        CHARRANGE range{span.start, span.end};
        SendMessageW(doc.edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        CHARFORMAT2W fmt{};
        fmt.cbSize = sizeof(fmt);
        fmt.dwMask = CFM_COLOR | CFM_BOLD | CFM_ITALIC;
        fmt.crTextColor = span.color;
        fmt.dwEffects = (span.bold ? CFE_BOLD : 0) | (span.italic ? CFE_ITALIC : 0);
        SendMessageW(doc.edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&fmt));
    }
    SendMessageW(doc.edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&saved));
    SendMessageW(doc.edit, EM_SETEVENTMASK, 0, oldMask);
    SendMessageW(doc.edit, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(doc.edit, nullptr, TRUE);
    applyingStyle_ = false;
}

void App::MarkModified(HWND edit) {
    if (applyingStyle_) {
        return;
    }
    for (int i = 0; i < static_cast<int>(documents_.size()); ++i) {
        if (documents_[i].edit == edit) {
            if (!documents_[i].modified) {
                documents_[i].modified = true;
                UpdateTabTitle(i);
            }
            ApplySyntax(documents_[i]);
            UpdateStatus();
            return;
        }
    }
}

void App::ShowOpenDialog() {
    OPENFILENAMEW ofn{};
    std::array<wchar_t, MAX_PATH> path{};
    static constexpr wchar_t zhFilter[] = L"代码和文本文件\0*.txt;*.c;*.h;*.cpp;*.hpp;*.cc;*.java;*.kt;*.kts;*.html;*.htm;*.json\0所有文件\0*.*\0";
    static constexpr wchar_t enFilter[] = L"Code and text files\0*.txt;*.c;*.h;*.cpp;*.hpp;*.cc;*.java;*.kt;*.kts;*.html;*.htm;*.json\0All files\0*.*\0";
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = uiLanguage_ == UiLanguage::Zh ? zhFilter : enFilter;
    ofn.lpstrFile = path.data();
    ofn.nMaxFile = static_cast<DWORD>(path.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        OpenDocument(path.data());
    }
}

void App::ShowFindDialog(bool replace) {
    findReplace_ = {};
    findReplace_.lStructSize = sizeof(findReplace_);
    findReplace_.hwndOwner = hwnd_;
    findReplace_.lpstrFindWhat = findBuffer_.data();
    findReplace_.wFindWhatLen = static_cast<WORD>(findBuffer_.size());
    findReplace_.lpstrReplaceWith = replaceBuffer_.data();
    findReplace_.wReplaceWithLen = static_cast<WORD>(replaceBuffer_.size());
    findReplace_.Flags = FR_DOWN | FR_HIDEWHOLEWORD;
    if (replace) {
        findDialog_ = ReplaceTextW(&findReplace_);
    } else {
        findDialog_ = FindTextW(&findReplace_);
    }
}

void App::FindNext(const std::wstring& needle, bool matchCase) {
    if (activeIndex_ < 0 || needle.empty()) {
        return;
    }
    HWND edit = documents_[activeIndex_].edit;
    CHARRANGE selection{};
    SendMessageW(edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    FINDTEXTEXW find{};
    find.chrg.cpMin = selection.cpMax;
    find.chrg.cpMax = -1;
    find.lpstrText = const_cast<wchar_t*>(needle.c_str());
    LRESULT result = SendMessageW(edit, EM_FINDTEXTEXW, matchCase ? FR_MATCHCASE : 0, reinterpret_cast<LPARAM>(&find));
    if (result < 0) {
        find.chrg.cpMin = 0;
        result = SendMessageW(edit, EM_FINDTEXTEXW, matchCase ? FR_MATCHCASE : 0, reinterpret_cast<LPARAM>(&find));
    }
    if (result >= 0) {
        SendMessageW(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&find.chrgText));
        SetFocus(edit);
    }
}

void App::ReplaceCurrent(const std::wstring& needle, const std::wstring& replacement, bool matchCase) {
    if (activeIndex_ < 0 || needle.empty()) {
        return;
    }
    HWND edit = documents_[activeIndex_].edit;
    CHARRANGE selection{};
    SendMessageW(edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    std::wstring selected = TextOf(edit).substr(static_cast<size_t>(selection.cpMin), static_cast<size_t>(selection.cpMax - selection.cpMin));
    auto normalize = [&](std::wstring value) {
        if (!matchCase) {
            std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
        }
        return value;
    };
    if (normalize(selected) == normalize(needle)) {
        SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(replacement.c_str()));
    }
    FindNext(needle, matchCase);
}

void App::HandleFindReplace(LPARAM lp) {
    auto* fr = reinterpret_cast<FINDREPLACEW*>(lp);
    if (fr->Flags & FR_DIALOGTERM) {
        findReplace_.hwndOwner = nullptr;
        findDialog_ = nullptr;
        return;
    }
    const bool matchCase = (fr->Flags & FR_MATCHCASE) != 0;
    if (fr->Flags & FR_FINDNEXT) {
        FindNext(fr->lpstrFindWhat, matchCase);
    } else if (fr->Flags & FR_REPLACE) {
        ReplaceCurrent(fr->lpstrFindWhat, fr->lpstrReplaceWith, matchCase);
    } else if (fr->Flags & FR_REPLACEALL) {
        for (int i = 0; i < 100000; ++i) {
            CHARRANGE before{};
            SendMessageW(documents_[activeIndex_].edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&before));
            ReplaceCurrent(fr->lpstrFindWhat, fr->lpstrReplaceWith, matchCase);
            CHARRANGE after{};
            SendMessageW(documents_[activeIndex_].edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&after));
            if (before.cpMin == after.cpMin && before.cpMax == after.cpMax) {
                break;
            }
        }
    }
}

std::wstring App::TextOf(HWND edit) const {
    const int length = GetWindowTextLengthW(edit);
    std::wstring text(static_cast<size_t>(length), L'\0');
    GetWindowTextW(edit, text.data(), length + 1);
    return text;
}

void App::SetText(HWND edit, const std::wstring& text) {
    applyingStyle_ = true;
    SetWindowTextW(edit, text.c_str());
    SendMessageW(edit, EM_EMPTYUNDOBUFFER, 0, 0);
    applyingStyle_ = false;
}

LRESULT App::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == findMsg_) {
        HandleFindReplace(lp);
        return 0;
    }
    switch (msg) {
    case WM_KEYDOWN: {
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (!ctrl) {
            break;
        }
        switch (wp) {
        case 'N':
            SendMessageW(hwnd_, WM_COMMAND, ID_FILE_NEW, 0);
            return 0;
        case 'O':
            SendMessageW(hwnd_, WM_COMMAND, ID_FILE_OPEN, 0);
            return 0;
        case 'S':
            SendMessageW(hwnd_, WM_COMMAND, shift ? ID_FILE_SAVE_AS : ID_FILE_SAVE, 0);
            return 0;
        case 'W':
            SendMessageW(hwnd_, WM_COMMAND, ID_FILE_CLOSE, 0);
            return 0;
        case 'F':
            SendMessageW(hwnd_, WM_COMMAND, ID_EDIT_FIND, 0);
            return 0;
        case 'H':
            SendMessageW(hwnd_, WM_COMMAND, ID_EDIT_REPLACE, 0);
            return 0;
        case 'Y':
            SendMessageW(hwnd_, WM_COMMAND, ID_EDIT_REDO, 0);
            return 0;
        case 'A':
            SendMessageW(hwnd_, WM_COMMAND, ID_EDIT_SELECT_ALL, 0);
            return 0;
        default:
            break;
        }
        break;
    }
    case WM_SIZE:
        Layout();
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, theme_.foreground);
        SetBkColor(dc, theme_.background);
        static HBRUSH brush = CreateSolidBrush(RGB(40, 44, 52));
        return reinterpret_cast<LRESULT>(brush);
    }
    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (hdr->hwndFrom == tabs_ && hdr->code == TCN_SELCHANGE) {
            ActivateDocument(TabCtrl_GetCurSel(tabs_));
        }
        return 0;
    }
    case WM_COMMAND: {
        if (HIWORD(wp) == EN_CHANGE) {
            MarkModified(reinterpret_cast<HWND>(lp));
            return 0;
        }
        if (HIWORD(wp) == EN_SELCHANGE) {
            UpdateStatus();
            return 0;
        }
        HWND edit = activeIndex_ >= 0 ? documents_[activeIndex_].edit : nullptr;
        switch (LOWORD(wp)) {
        case ID_FILE_NEW:
            NewDocument();
            return 0;
        case ID_FILE_OPEN:
            ShowOpenDialog();
            return 0;
        case ID_FILE_SAVE:
            SaveDocument(activeIndex_);
            return 0;
        case ID_FILE_SAVE_AS:
            SaveDocumentAs(activeIndex_);
            return 0;
        case ID_FILE_CLOSE:
            CloseDocument(activeIndex_);
            return 0;
        case ID_FILE_EXIT:
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            return 0;
        case ID_EDIT_UNDO:
            SendMessageW(edit, EM_UNDO, 0, 0);
            return 0;
        case ID_EDIT_REDO:
            SendMessageW(edit, EM_REDO, 0, 0);
            return 0;
        case ID_EDIT_CUT:
            SendMessageW(edit, WM_CUT, 0, 0);
            return 0;
        case ID_EDIT_COPY:
            SendMessageW(edit, WM_COPY, 0, 0);
            return 0;
        case ID_EDIT_PASTE:
            SendMessageW(edit, WM_PASTE, 0, 0);
            return 0;
        case ID_EDIT_SELECT_ALL:
            SendMessageW(edit, EM_SETSEL, 0, -1);
            return 0;
        case ID_EDIT_FIND:
            ShowFindDialog(false);
            return 0;
        case ID_EDIT_REPLACE:
            ShowFindDialog(true);
            return 0;
        case ID_VIEW_TOGGLE_LANGUAGE:
        {
            const UiLanguage oldLanguage = uiLanguage_;
            uiLanguage_ = uiLanguage_ == UiLanguage::Zh ? UiLanguage::En : UiLanguage::Zh;
            CreateMenus();
            for (int i = 0; i < static_cast<int>(documents_.size()); ++i) {
                if (documents_[i].path.empty() && documents_[i].title == (oldLanguage == UiLanguage::Zh ? L"未命名" : L"Untitled")) {
                    documents_[i].title = T(L"untitled");
                    UpdateTabTitle(i);
                }
            }
            UpdateStatus();
            DrawMenuBar(hwnd_);
            return 0;
        }
        default:
            break;
        }
        return 0;
    }
    case WM_CLOSE:
        closing_ = true;
        while (!documents_.empty()) {
            if (!CloseDocument(static_cast<int>(documents_.size() - 1))) {
                closing_ = false;
                return 0;
            }
        }
        DestroyWindow(hwnd_);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int show) {
    App app;
    int result = app.Run(instance, show);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(commandLine, &argc);
    if (argv) {
        LocalFree(argv);
    }
    return result;
}
