#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <shellapi.h>
#include <windowsx.h>

#include "resource.h"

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
constexpr int kGutterWidth = 56;
constexpr int kTabCloseSize = 16;
constexpr int kTabWidth = 168;
constexpr int kMaxRecentFiles = 8;
constexpr int kMaxHighlightedChars = 350000;
constexpr LONG kEditorFontTwips = 210;
constexpr LONG kEditorLineSpacingTwips = 300;
constexpr int kGutterBaselineOffset = 2;
constexpr UINT kFindMessage = WM_APP + 10;
constexpr UINT kSyntaxTimer = 2;
constexpr UINT kRecentBase = 2000;
constexpr UINT kEncodingReopenBase = 2100;
constexpr UINT kEncodingConvertBase = 2200;
constexpr UINT kLineEndingBase = 2300;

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
    ID_FILE_CLOSE_OTHER,
    ID_FILE_CLOSE_RIGHT,
    ID_FILE_CLOSE_ALL,
    ID_VIEW_WORD_WRAP,
    ID_VIEW_TOGGLE_THEME,
    ID_VIEW_TOGGLE_LANGUAGE,
    ID_TAB_PREV,
    ID_TAB_NEXT,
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

enum class TextEncoding {
    Utf8,
    Utf8Bom,
    Utf16Le,
    Utf16Be,
    Gbk,
    Ansi,
};

enum class LineEnding {
    Crlf,
    Lf,
};

constexpr std::array<TextEncoding, 6> kTextEncodings = {
    TextEncoding::Utf8,
    TextEncoding::Utf8Bom,
    TextEncoding::Utf16Le,
    TextEncoding::Utf16Be,
    TextEncoding::Gbk,
    TextEncoding::Ansi,
};

struct Theme {
    COLORREF background = RGB(40, 44, 52);
    COLORREF chrome = RGB(33, 37, 43);
    COLORREF border = RGB(28, 31, 36);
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
    HWND gutter = nullptr;
    std::wstring path;
    std::wstring title = L"Untitled";
    Language language = Language::Plain;
    TextEncoding encoding = TextEncoding::Utf8;
    LineEnding lineEnding = LineEnding::Crlf;
    bool modified = false;
    bool pendingSyntax = false;
    bool syntaxLimited = false;
};

std::wstring LineEndingName(LineEnding lineEnding) {
    return lineEnding == LineEnding::Lf ? L"LF" : L"CRLF";
}

LineEnding DetectLineEnding(std::wstring_view text) {
    int crlf = 0;
    int lf = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\n') {
            if (i > 0 && text[i - 1] == L'\r') {
                ++crlf;
            } else {
                ++lf;
            }
        }
    }
    return lf > crlf ? LineEnding::Lf : LineEnding::Crlf;
}

std::wstring NormalizeLineEndings(std::wstring_view text, LineEnding target) {
    std::wstring lfText;
    lfText.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n') {
                lfText.push_back(L'\n');
                ++i;
            } else {
                lfText.push_back(L'\n');
            }
        } else {
            lfText.push_back(text[i]);
        }
    }
    if (target == LineEnding::Lf) {
        return lfText;
    }
    std::wstring crlfText;
    crlfText.reserve(lfText.size() + 16);
    for (wchar_t ch : lfText) {
        if (ch == L'\n') {
            crlfText += L"\r\n";
        } else {
            crlfText.push_back(ch);
        }
    }
    return crlfText;
}

std::wstring EncodingName(TextEncoding encoding) {
    switch (encoding) {
    case TextEncoding::Utf8Bom:
        return L"UTF-8 BOM";
    case TextEncoding::Utf16Le:
        return L"UTF-16 LE";
    case TextEncoding::Utf16Be:
        return L"UTF-16 BE";
    case TextEncoding::Gbk:
        return L"GBK";
    case TextEncoding::Ansi:
        return L"ANSI";
    default:
        return L"UTF-8";
    }
}

std::optional<std::wstring> DecodeCodePage(std::string_view bytes, UINT codePage, DWORD flags) {
    if (bytes.empty()) {
        return std::wstring{};
    }
    int needed = MultiByteToWideChar(codePage, flags, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (needed <= 0) {
        return std::nullopt;
    }
    std::wstring result(static_cast<size_t>(needed), L'\0');
    if (MultiByteToWideChar(codePage, flags, bytes.data(), static_cast<int>(bytes.size()), result.data(), needed) <= 0) {
        return std::nullopt;
    }
    return result;
}

std::optional<std::wstring> DecodeUtf16(std::string_view bytes, bool bigEndian) {
    if (bytes.size() % 2 != 0) {
        return std::nullopt;
    }
    std::wstring result(bytes.size() / 2, L'\0');
    for (size_t i = 0; i < result.size(); ++i) {
        const auto first = static_cast<unsigned char>(bytes[i * 2]);
        const auto second = static_cast<unsigned char>(bytes[i * 2 + 1]);
        result[i] = static_cast<wchar_t>(bigEndian ? ((first << 8) | second) : (first | (second << 8)));
    }
    return result;
}

std::optional<std::wstring> DecodeBytes(std::string_view bytes, TextEncoding encoding) {
    switch (encoding) {
    case TextEncoding::Utf8:
    case TextEncoding::Utf8Bom:
        return DecodeCodePage(bytes, CP_UTF8, MB_ERR_INVALID_CHARS);
    case TextEncoding::Utf16Le:
        return DecodeUtf16(bytes, false);
    case TextEncoding::Utf16Be:
        return DecodeUtf16(bytes, true);
    case TextEncoding::Gbk:
        return DecodeCodePage(bytes, 936, 0);
    case TextEncoding::Ansi:
        return DecodeCodePage(bytes, CP_ACP, 0);
    default:
        return std::nullopt;
    }
}

std::optional<std::wstring> DecodeFileBytes(std::string bytes, TextEncoding requested, TextEncoding& actual) {
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF && static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
        actual = TextEncoding::Utf8Bom;
        return DecodeBytes(bytes, TextEncoding::Utf8);
    }
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) {
        bytes.erase(0, 2);
        actual = TextEncoding::Utf16Le;
        return DecodeBytes(bytes, TextEncoding::Utf16Le);
    }
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF) {
        bytes.erase(0, 2);
        actual = TextEncoding::Utf16Be;
        return DecodeBytes(bytes, TextEncoding::Utf16Be);
    }
    actual = requested;
    return DecodeBytes(bytes, requested);
}

std::optional<std::wstring> AutoDecodeFileBytes(const std::string& bytes, TextEncoding& actual) {
    if (auto decoded = DecodeFileBytes(bytes, TextEncoding::Utf8, actual)) {
        return decoded;
    }
    actual = TextEncoding::Ansi;
    return DecodeBytes(bytes, TextEncoding::Ansi);
}

std::optional<std::string> EncodeCodePage(std::wstring_view text, UINT codePage) {
    if (text.empty()) {
        return std::string{};
    }
    int needed = WideCharToMultiByte(codePage, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return std::nullopt;
    }
    std::string result(static_cast<size_t>(needed), '\0');
    if (WideCharToMultiByte(codePage, 0, text.data(), static_cast<int>(text.size()), result.data(), needed, nullptr, nullptr) <= 0) {
        return std::nullopt;
    }
    return result;
}

std::optional<std::string> EncodeText(std::wstring_view text, TextEncoding encoding) {
    switch (encoding) {
    case TextEncoding::Utf8:
        return EncodeCodePage(text, CP_UTF8);
    case TextEncoding::Utf8Bom:
        if (auto encoded = EncodeCodePage(text, CP_UTF8)) {
            encoded->insert(0, "\xEF\xBB\xBF", 3);
            return encoded;
        }
        return std::nullopt;
    case TextEncoding::Gbk:
        return EncodeCodePage(text, 936);
    case TextEncoding::Ansi:
        return EncodeCodePage(text, CP_ACP);
    case TextEncoding::Utf16Le: {
        std::string result;
        result.push_back(static_cast<char>(0xFF));
        result.push_back(static_cast<char>(0xFE));
        for (wchar_t ch : text) {
            result.push_back(static_cast<char>(ch & 0xFF));
            result.push_back(static_cast<char>((ch >> 8) & 0xFF));
        }
        return result;
    }
    case TextEncoding::Utf16Be: {
        std::string result;
        result.push_back(static_cast<char>(0xFE));
        result.push_back(static_cast<char>(0xFF));
        for (wchar_t ch : text) {
            result.push_back(static_cast<char>((ch >> 8) & 0xFF));
            result.push_back(static_cast<char>(ch & 0xFF));
        }
        return result;
    }
    default:
        return std::nullopt;
    }
}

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

void EnableNativeDarkControlMode() {
    HMODULE uxTheme = LoadLibraryW(L"uxtheme.dll");
    if (!uxTheme) {
        return;
    }
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setPreferredAppMode = reinterpret_cast<SetPreferredAppModeFn>(
        GetProcAddress(uxTheme, MAKEINTRESOURCEA(135)));
    auto flushMenuThemes = reinterpret_cast<FlushMenuThemesFn>(
        GetProcAddress(uxTheme, MAKEINTRESOURCEA(136)));
    if (setPreferredAppMode) {
        setPreferredAppMode(1);
    }
    if (flushMenuThemes) {
        flushMenuThemes();
    }
}

void ApplyNativeControlTheme(HWND hwnd, bool dark) {
    HMODULE uxTheme = LoadLibraryW(L"uxtheme.dll");
    if (!uxTheme) {
        return;
    }
    using SetWindowThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
    auto setWindowTheme = reinterpret_cast<SetWindowThemeFn>(
        GetProcAddress(uxTheme, "SetWindowTheme"));
    if (setWindowTheme) {
        setWindowTheme(hwnd, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    }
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

bool FileExists(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring ModuleDirectory() {
    std::array<wchar_t, MAX_PATH> path{};
    GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    std::wstring result(path.data());
    const size_t slash = result.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : result.substr(0, slash);
}

std::wstring SettingsPath() {
    return ModuleDirectory() + L"\\Note.ini";
}

std::wstring EscapeIniValue(std::wstring value) {
    std::replace(value.begin(), value.end(), L'\n', L' ');
    std::replace(value.begin(), value.end(), L'\r', L' ');
    return value;
}

Theme MakeTheme(bool dark) {
    if (dark) {
        return {};
    }
    Theme theme;
    theme.background = RGB(250, 250, 250);
    theme.chrome = RGB(242, 244, 247);
    theme.border = RGB(205, 211, 219);
    theme.foreground = RGB(36, 41, 47);
    theme.selection = RGB(205, 224, 255);
    theme.currentLine = RGB(238, 242, 247);
    theme.lineNumber = RGB(106, 115, 125);
    theme.keyword = RGB(128, 90, 213);
    theme.type = RGB(3, 102, 214);
    theme.string = RGB(34, 134, 58);
    theme.comment = RGB(87, 96, 106);
    theme.number = RGB(181, 111, 23);
    theme.operatorColor = RGB(9, 105, 218);
    theme.tag = RGB(207, 34, 46);
    return theme;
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

std::vector<long> BuildRichEditPositionMap(std::wstring_view text) {
    std::vector<long> positions(text.size() + 1, 0);
    long richPos = 0;
    size_t i = 0;
    while (i < text.size()) {
        positions[i] = richPos;
        if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') {
            positions[i + 1] = richPos;
            ++richPos;
            i += 2;
        } else {
            ++richPos;
            ++i;
        }
    }
    positions[text.size()] = richPos;
    return positions;
}

void AddOffsetSpans(std::vector<TextSpan>& target, const std::vector<TextSpan>& source, size_t offset) {
    for (const TextSpan& span : source) {
        target.push_back({
            static_cast<long>(span.start + static_cast<long>(offset)),
            static_cast<long>(span.end + static_cast<long>(offset)),
            span.color,
            span.bold,
            span.italic,
        });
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
        if (text[i] == L'#') {
            size_t lineStart = i;
            while (lineStart > 0 && text[lineStart - 1] != L'\n' && text[lineStart - 1] != L'\r') {
                --lineStart;
            }
            bool onlyWhitespace = true;
            for (size_t j = lineStart; j < i; ++j) {
                if (text[j] != L' ' && text[j] != L'\t') {
                    onlyWhitespace = false;
                    break;
                }
            }
            if (onlyWhitespace) {
                const size_t start = i;
                while (i < text.size() && text[i] != L'\n') {
                    ++i;
                }
                AddSpan(spans, start, i, theme.keyword, true);
                continue;
            }
        }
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

std::vector<TextSpan> HighlightCss(std::wstring_view text, const Theme& theme) {
    std::vector<TextSpan> spans;
    size_t i = 0;
    while (i < text.size()) {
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
        if (text[i] == L'#' || text[i] == L'.') {
            const size_t start = i++;
            while (i < text.size() && (IsIdent(text[i]) || text[i] == L'-')) {
                ++i;
            }
            AddSpan(spans, start, i, text[start] == L'#' ? theme.number : theme.tag, true);
            continue;
        }
        if (IsIdentStart(text[i]) || text[i] == L'-') {
            const size_t start = i++;
            while (i < text.size() && (IsIdent(text[i]) || text[i] == L'-')) {
                ++i;
            }
            size_t probe = i;
            while (probe < text.size() && std::iswspace(text[probe])) {
                ++probe;
            }
            AddSpan(spans, start, i, probe < text.size() && text[probe] == L':' ? theme.type : theme.keyword, probe >= text.size() || text[probe] != L':');
            continue;
        }
        if (IsDigit(text[i])) {
            const size_t start = i++;
            while (i < text.size() && (IsDigit(text[i]) || text[i] == L'.' || text[i] == L'%')) {
                ++i;
            }
            while (i < text.size() && IsIdent(text[i])) {
                ++i;
            }
            AddSpan(spans, start, i, theme.number);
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
    const std::wstring lowerText = Lower(std::wstring(text));
    size_t search = 0;
    while ((search = lowerText.find(L"<style", search)) != std::wstring::npos) {
        const size_t openEnd = lowerText.find(L'>', search);
        if (openEnd == std::wstring::npos) {
            break;
        }
        const size_t bodyStart = openEnd + 1;
        const size_t closeStart = lowerText.find(L"</style", bodyStart);
        if (closeStart == std::wstring::npos) {
            break;
        }
        AddOffsetSpans(spans, HighlightCss(text.substr(bodyStart, closeStart - bodyStart), theme), bodyStart);
        search = closeStart + 8;
    }
    search = 0;
    while ((search = lowerText.find(L"<script", search)) != std::wstring::npos) {
        const size_t openEnd = lowerText.find(L'>', search);
        if (openEnd == std::wstring::npos) {
            break;
        }
        const size_t bodyStart = openEnd + 1;
        const size_t closeStart = lowerText.find(L"</script", bodyStart);
        if (closeStart == std::wstring::npos) {
            break;
        }
        AddOffsetSpans(spans, HighlightCLike(text.substr(bodyStart, closeStart - bodyStart), Language::Java, theme), bodyStart);
        search = closeStart + 9;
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
    bool darkTheme_ = true;
    bool wordWrap_ = true;
    std::vector<Document> documents_;
    std::vector<std::wstring> recentFiles_;
    int activeIndex_ = -1;
    UINT findMsg_ = 0;
    FINDREPLACEW findReplace_ = {};
    HWND findDialog_ = nullptr;
    std::array<wchar_t, 256> findBuffer_ = {};
    std::array<wchar_t, 256> replaceBuffer_ = {};
    bool applyingStyle_ = false;
    bool closing_ = false;
    RECT statusWrapRect_ = {};
    RECT statusLineEndingRect_ = {};
    RECT statusEncodingRect_ = {};

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref);
    static LRESULT CALLBACK GutterProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref);
    static LRESULT CALLBACK TabBarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref);
    static LRESULT CALLBACK StatusProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    void LoadSettings();
    void SaveSettings();
    void CreateMainWindow(int show);
    void CreateMenus();
    void CreateControls();
    void Layout();
    void ApplyUiTheme();
    HWND CreateEditor();
    HWND CreateGutter();
    void NewDocument();
    bool OpenDocument(const std::wstring& path);
    void OpenCommandLineFiles();
    void OpenDroppedFiles(HDROP drop);
    bool SaveDocument(int index);
    bool SaveDocumentAs(int index);
    bool CloseDocument(int index);
    void CloseOtherDocuments(int index);
    void CloseRightDocuments(int index);
    void CloseAllDocuments();
    void ActivateDocument(int index);
    void ActivateNextDocument(int direction);
    void UpdateTabTitle(int index);
    void UpdateStatus();
    void UpdateStatusSegmentHitRect(RECT& target, const std::wstring& prefix, const std::wstring& text);
    void UpdateWindowTitle();
    void AddRecentFile(const std::wstring& path);
    std::wstring DisplayTitle(int index) const;
    void PaintTabBar(HDC dc);
    void DrawTabItem(HDC dc, int index, RECT rc);
    int HitTestTab(POINT pt) const;
    int HitTestTabClose(POINT pt) const;
    void ApplyEditorTheme(HWND edit);
    void ApplyEditorParagraphFormat(HWND edit);
    void ApplyAllEditorThemes();
    void ApplySyntax(Document& doc, bool force = false);
    void ScheduleSyntax(Document& doc);
    void ApplyPendingSyntax();
    void PaintGutter(HWND gutter, HDC dc);
    void InvalidateActiveGutter();
    void SetWordWrap(bool enabled);
    void ToggleTheme();
    void ShowLineEndingMenu(POINT screenPt);
    void ConvertActiveLineEnding(LineEnding lineEnding);
    void ShowEncodingMenu(POINT screenPt);
    void ReopenActiveWithEncoding(TextEncoding encoding);
    void ConvertActiveToEncoding(TextEncoding encoding);
    void InsertAutoIndent(HWND edit);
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
        {L"close_plain", L"关闭标签", L"Close Tab"},
        {L"close_other", L"关闭其他标签", L"Close Other Tabs"},
        {L"close_right", L"关闭右侧标签", L"Close Tabs to the Right"},
        {L"close_all", L"关闭所有标签", L"Close All Tabs"},
        {L"recent_files", L"最近文件", L"Recent Files"},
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
        {L"word_wrap", L"自动换行", L"Word Wrap"},
        {L"light_theme", L"切换到浅色主题", L"Switch to Light Theme"},
        {L"dark_theme", L"切换到深色主题", L"Switch to Dark Theme"},
        {L"previous_tab", L"上一个标签\tCtrl+PgUp", L"Previous Tab\tCtrl+PgUp"},
        {L"next_tab", L"下一个标签\tCtrl+PgDn", L"Next Tab\tCtrl+PgDn"},
        {L"toggle_language", L"切换界面语言", L"Toggle UI Language"},
        {L"untitled", L"未命名", L"Untitled"},
        {L"modified", L"已修改", L"Modified"},
        {L"ready", L"就绪", L"Ready"},
        {L"ln", L"行", L"Ln"},
        {L"col", L"列", L"Col"},
        {L"wrap", L"自动换行", L"Wrap"},
        {L"no_wrap", L"不换行", L"No Wrap"},
        {L"highlight_limited", L"高亮已限制", L"Highlight limited"},
        {L"bracket_ok", L"括号匹配", L"Bracket OK"},
        {L"bracket_missing", L"缺少匹配括号", L"Bracket missing"},
        {L"save_changes", L"文件已修改，是否保存？", L"This file has been modified. Save changes?"},
        {L"error_open", L"无法打开文件。", L"Unable to open file."},
        {L"error_save", L"无法保存文件。", L"Unable to save file."},
        {L"reopen_with_encoding", L"以其他编码重新打开", L"Reopen with Other Encoding"},
        {L"convert_to_encoding", L"转换为其他编码并保存", L"Convert and Save with Other Encoding"},
        {L"select_line_ending", L"选择行尾序列", L"Select End of Line Sequence"},
        {L"encoding_need_file", L"当前标签页尚未保存，无法重新按编码打开。", L"Save this tab before reopening it with another encoding."},
        {L"encoding_discard_changes", L"重新打开会放弃当前标签页未保存的修改。是否继续？", L"Reopening will discard unsaved changes in this tab. Continue?"},
        {L"error_encoding", L"无法使用所选编码处理该文件。", L"Unable to process this file with the selected encoding."},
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
    EnableNativeDarkControlMode();
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_TAB_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    findMsg_ = RegisterWindowMessageW(FINDMSGSTRINGW);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    LoadSettings();
    CreateMainWindow(show);
    OpenCommandLineFiles();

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

void App::LoadSettings() {
    darkTheme_ = GetPrivateProfileIntW(L"View", L"DarkTheme", 1, SettingsPath().c_str()) != 0;
    wordWrap_ = GetPrivateProfileIntW(L"Editor", L"WordWrap", 1, SettingsPath().c_str()) != 0;
    uiLanguage_ = GetPrivateProfileIntW(L"View", L"Language", 0, SettingsPath().c_str()) == 0 ? UiLanguage::Zh : UiLanguage::En;
    theme_ = MakeTheme(darkTheme_);

    recentFiles_.clear();
    for (int i = 0; i < kMaxRecentFiles; ++i) {
        std::array<wchar_t, MAX_PATH> value{};
        std::wstring key = L"File" + std::to_wstring(i);
        GetPrivateProfileStringW(L"Recent", key.c_str(), L"", value.data(), static_cast<DWORD>(value.size()), SettingsPath().c_str());
        if (value[0] != L'\0' && FileExists(value.data())) {
            recentFiles_.push_back(value.data());
        }
    }
}

void App::SaveSettings() {
    const std::wstring path = SettingsPath();
    WritePrivateProfileStringW(L"View", L"DarkTheme", darkTheme_ ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"View", L"Language", uiLanguage_ == UiLanguage::Zh ? L"0" : L"1", path.c_str());
    WritePrivateProfileStringW(L"Editor", L"WordWrap", wordWrap_ ? L"1" : L"0", path.c_str());

    RECT rc{};
    if (hwnd_ && GetWindowRect(hwnd_, &rc)) {
        WritePrivateProfileStringW(L"Window", L"Left", std::to_wstring(rc.left).c_str(), path.c_str());
        WritePrivateProfileStringW(L"Window", L"Top", std::to_wstring(rc.top).c_str(), path.c_str());
        WritePrivateProfileStringW(L"Window", L"Width", std::to_wstring(rc.right - rc.left).c_str(), path.c_str());
        WritePrivateProfileStringW(L"Window", L"Height", std::to_wstring(rc.bottom - rc.top).c_str(), path.c_str());
        WritePrivateProfileStringW(L"Window", L"Maximized", IsZoomed(hwnd_) ? L"1" : L"0", path.c_str());
    }

    for (int i = 0; i < kMaxRecentFiles; ++i) {
        std::wstring key = L"File" + std::to_wstring(i);
        WritePrivateProfileStringW(L"Recent", key.c_str(), i < static_cast<int>(recentFiles_.size()) ? EscapeIniValue(recentFiles_[i]).c_str() : L"", path.c_str());
    }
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
    if (msg == WM_VSCROLL || msg == WM_MOUSEWHEEL || msg == WM_KEYUP || msg == WM_LBUTTONUP) {
        app->InvalidateActiveGutter();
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
        case VK_PRIOR:
            command = ID_TAB_PREV;
            break;
        case VK_NEXT:
            command = ID_TAB_NEXT;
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

LRESULT CALLBACK App::GutterProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto* app = reinterpret_cast<App*>(ref);
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        app->PaintGutter(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK App::TabBarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto* app = reinterpret_cast<App*>(ref);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        app->PaintTabBar(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd, &pt);
        const int closeIndex = app->HitTestTabClose(pt);
        if (closeIndex >= 0) {
            app->CloseDocument(closeIndex);
            return 0;
        }
        const int tabIndex = app->HitTestTab(pt);
        if (tabIndex >= 0) {
            app->ActivateDocument(tabIndex);
            return 0;
        }
        break;
    }
    case WM_RBUTTONUP: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd, &pt);
        SendMessageW(app->hwnd_, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd), MAKELPARAM(pt.x, pt.y));
        return 0;
    }
    default:
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK App::StatusProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto* app = reinterpret_cast<App*>(ref);
    switch (msg) {
    case WM_SETCURSOR: {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(hwnd, &pt);
        if (PtInRect(&app->statusWrapRect_, pt) || PtInRect(&app->statusLineEndingRect_, pt) || PtInRect(&app->statusEncodingRect_, pt)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    }
    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (PtInRect(&app->statusWrapRect_, pt)) {
            app->SetWordWrap(!app->wordWrap_);
            return 0;
        }
        if (PtInRect(&app->statusLineEndingRect_, pt)) {
            ClientToScreen(hwnd, &pt);
            app->ShowLineEndingMenu(pt);
            return 0;
        }
        if (PtInRect(&app->statusEncodingRect_, pt)) {
            ClientToScreen(hwnd, &pt);
            app->ShowEncodingMenu(pt);
            return 0;
        }
        break;
    }
    default:
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void App::CreateMainWindow(int show) {
    WNDCLASSW wc{};
    wc.hInstance = instance_;
    wc.lpfnWndProc = App::WndProc;
    wc.lpszClassName = L"NoteEditorWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_APP_ICON));
    if (!wc.hIcon) {
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    wc.hbrBackground = CreateSolidBrush(theme_.background);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        FatalWin32(L"RegisterClassW");
        PostQuitMessage(1);
        return;
    }

    const std::wstring settings = SettingsPath();
    int left = GetPrivateProfileIntW(L"Window", L"Left", CW_USEDEFAULT, settings.c_str());
    int top = GetPrivateProfileIntW(L"Window", L"Top", CW_USEDEFAULT, settings.c_str());
    int width = GetPrivateProfileIntW(L"Window", L"Width", 1100, settings.c_str());
    int height = GetPrivateProfileIntW(L"Window", L"Height", 760, settings.c_str());

    hwnd_ = CreateWindowExW(
        0, wc.lpszClassName, T(L"app").c_str(), WS_OVERLAPPEDWINDOW,
        left, top, width, height,
        nullptr, nullptr, instance_, this);
    if (!hwnd_) {
        FatalWin32(L"CreateWindowExW(main window)");
        PostQuitMessage(1);
        return;
    }
    HICON smallIcon = reinterpret_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (wc.hIcon) {
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(wc.hIcon));
    }
    if (smallIcon) {
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    }
    CreateMenus();
    CreateControls();
    NewDocument();
    DragAcceptFiles(hwnd_, TRUE);
    ShowWindow(hwnd_, GetPrivateProfileIntW(L"Window", L"Maximized", 0, settings.c_str()) ? SW_SHOWMAXIMIZED : show);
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
    AppendMenuW(file, MF_STRING, ID_FILE_CLOSE_OTHER, T(L"close_other").c_str());
    AppendMenuW(file, MF_STRING, ID_FILE_CLOSE_RIGHT, T(L"close_right").c_str());
    AppendMenuW(file, MF_STRING, ID_FILE_CLOSE_ALL, T(L"close_all").c_str());
    if (!recentFiles_.empty()) {
        HMENU recent = CreatePopupMenu();
        for (int i = 0; i < static_cast<int>(recentFiles_.size()); ++i) {
            std::wstring label = std::to_wstring(i + 1) + L". " + BaseName(recentFiles_[i]);
            AppendMenuW(recent, MF_STRING, kRecentBase + i, label.c_str());
        }
        AppendMenuW(file, MF_POPUP, reinterpret_cast<UINT_PTR>(recent), T(L"recent_files").c_str());
    }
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
    AppendMenuW(view, MF_STRING | (wordWrap_ ? MF_CHECKED : MF_UNCHECKED), ID_VIEW_WORD_WRAP, T(L"word_wrap").c_str());
    AppendMenuW(view, MF_STRING, ID_VIEW_TOGGLE_THEME, darkTheme_ ? T(L"light_theme").c_str() : T(L"dark_theme").c_str());
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, ID_TAB_PREV, T(L"previous_tab").c_str());
    AppendMenuW(view, MF_STRING, ID_TAB_NEXT, T(L"next_tab").c_str());
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, ID_VIEW_TOGGLE_LANGUAGE, T(L"toggle_language").c_str());
    AppendMenuW(main, MF_POPUP, reinterpret_cast<UINT_PTR>(view), T(L"view").c_str());

    SetMenu(hwnd_, main);
}

void App::CreateControls() {
    uiFont_ = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    editorFont_ = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Cascadia Mono");

    tabs_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SS_NOTIFY,
        0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
    status_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SS_LEFT | SS_CENTERIMAGE | SS_NOTIFY,
        0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
    if (!tabs_ || !status_) {
        FatalWin32(L"CreateControls");
        PostQuitMessage(1);
        return;
    }
    SendMessageW(tabs_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    SetWindowSubclass(tabs_, App::TabBarProc, 1, reinterpret_cast<DWORD_PTR>(this));
    SendMessageW(status_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    SetWindowSubclass(status_, App::StatusProc, 1, reinterpret_cast<DWORD_PTR>(this));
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
        WS_CHILD | WS_CLIPSIBLINGS | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_WANTRETURN | ES_NOHIDESEL | ES_AUTOHSCROLL | ES_AUTOVSCROLL,
        0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
    if (!edit) {
        FatalWin32(L"CreateWindowExW(editor)");
        return nullptr;
    }
    ApplyNativeControlTheme(edit, darkTheme_);
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(editorFont_), TRUE);
    SendMessageW(edit, EM_SETBKGNDCOLOR, 0, theme_.background);
    SendMessageW(edit, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE);
    SendMessageW(edit, EM_SETLIMITTEXT, 0, 0);
    SetWindowSubclass(edit, App::EditProc, 1, reinterpret_cast<DWORD_PTR>(this));
    ApplyEditorTheme(edit);
    SendMessageW(edit, EM_SETTARGETDEVICE, 0, wordWrap_ ? 0 : 1);
    ShowScrollBar(edit, SB_HORZ, !wordWrap_);
    return edit;
}

HWND App::CreateGutter() {
    HWND gutter = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
    if (!gutter) {
        FatalWin32(L"CreateWindowExW(gutter)");
        return nullptr;
    }
    SendMessageW(gutter, WM_SETFONT, reinterpret_cast<WPARAM>(editorFont_), TRUE);
    SetWindowSubclass(gutter, App::GutterProc, 1, reinterpret_cast<DWORD_PTR>(this));
    return gutter;
}

void App::ApplyEditorTheme(HWND edit) {
    ApplyNativeControlTheme(edit, darkTheme_);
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
    fmt.yHeight = kEditorFontTwips;
    wcscpy_s(fmt.szFaceName, L"Cascadia Mono");
    SendMessageW(edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&fmt));
    ApplyEditorParagraphFormat(edit);
    SendMessageW(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&saved));
    SendMessageW(edit, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(edit, nullptr, TRUE);
}

void App::ApplyEditorParagraphFormat(HWND edit) {
    PARAFORMAT2 paragraph{};
    paragraph.cbSize = sizeof(paragraph);
    paragraph.dwMask = PFM_LINESPACING | PFM_SPACEBEFORE | PFM_SPACEAFTER;
    paragraph.bLineSpacingRule = 4;
    paragraph.dyLineSpacing = kEditorLineSpacingTwips;
    paragraph.dySpaceBefore = 0;
    paragraph.dySpaceAfter = 0;
    SendMessageW(edit, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&paragraph));
}

void App::Layout() {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    MoveWindow(tabs_, 0, 0, rc.right, kTabHeight, TRUE);
    const int statusTop = std::max<LONG>(kTabHeight, rc.bottom - kStatusHeight);
    MoveWindow(status_, 0, statusTop, rc.right, kStatusHeight, TRUE);
    for (Document& doc : documents_) {
        const int editorHeight = std::max<LONG>(0, statusTop - kTabHeight);
        MoveWindow(doc.gutter, 0, kTabHeight, kGutterWidth, editorHeight, TRUE);
        MoveWindow(doc.edit, kGutterWidth, kTabHeight, std::max<LONG>(0, rc.right - kGutterWidth), editorHeight, TRUE);
    }
    SetWindowPos(status_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    InvalidateRect(status_, nullptr, TRUE);
}

void App::NewDocument() {
    Document doc;
    doc.edit = CreateEditor();
    doc.gutter = CreateGutter();
    if (!doc.edit || !doc.gutter) {
        return;
    }
    doc.title = T(L"untitled");
    doc.language = Language::Plain;
    documents_.push_back(doc);
    ActivateDocument(static_cast<int>(documents_.size() - 1));
    InvalidateRect(tabs_, nullptr, TRUE);
    Layout();
}

bool App::OpenDocument(const std::wstring& path) {
    if (!FileExists(path)) {
        MessageBoxW(hwnd_, T(L"error_open").c_str(), T(L"app").c_str(), MB_ICONERROR);
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        MessageBoxW(hwnd_, T(L"error_open").c_str(), T(L"app").c_str(), MB_ICONERROR);
        return false;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    TextEncoding encoding = TextEncoding::Utf8;
    std::optional<std::wstring> decoded = AutoDecodeFileBytes(buffer.str(), encoding);
    if (!decoded) {
        MessageBoxW(hwnd_, T(L"error_open").c_str(), T(L"app").c_str(), MB_ICONERROR);
        return false;
    }
    const LineEnding lineEnding = DetectLineEnding(*decoded);

    Document doc;
    doc.edit = CreateEditor();
    doc.gutter = CreateGutter();
    if (!doc.edit || !doc.gutter) {
        return false;
    }
    doc.path = path;
    doc.title = BaseName(path);
    doc.language = DetectLanguage(path);
    doc.encoding = encoding;
    doc.lineEnding = lineEnding;
    documents_.push_back(doc);
    SetText(documents_.back().edit, *decoded);
    documents_.back().modified = false;

    ActivateDocument(static_cast<int>(documents_.size() - 1));
    InvalidateRect(tabs_, nullptr, TRUE);
    ApplySyntax(documents_.back(), true);
    AddRecentFile(path);
    return true;
}

void App::OpenCommandLineFiles() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return;
    }
    int opened = 0;
    for (int i = 1; i < argc; ++i) {
        if (FileExists(argv[i]) && OpenDocument(argv[i])) {
            ++opened;
        }
    }
    LocalFree(argv);
    if (opened > 0 && !documents_.empty() && documents_.front().path.empty() && !documents_.front().modified && documents_.front().title == T(L"untitled")) {
        CloseDocument(0);
    }
}

void App::OpenDroppedFiles(HDROP drop) {
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    int opened = 0;
    for (UINT i = 0; i < count; ++i) {
        std::array<wchar_t, MAX_PATH> path{};
        DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()));
        if (FileExists(path.data()) && OpenDocument(path.data())) {
            ++opened;
        }
    }
    DragFinish(drop);
    if (opened > 0 && documents_.size() > 1 && documents_.front().path.empty() && !documents_.front().modified && documents_.front().title == T(L"untitled")) {
        CloseDocument(0);
    }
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
    const std::wstring text = NormalizeLineEndings(TextOf(documents_[index].edit), documents_[index].lineEnding);
    std::optional<std::string> bytes = EncodeText(text, documents_[index].encoding);
    if (!bytes) {
        MessageBoxW(hwnd_, T(L"error_encoding").c_str(), T(L"app").c_str(), MB_ICONERROR);
        return false;
    }
    file.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
    documents_[index].modified = false;
    UpdateTabTitle(index);
    UpdateStatus();
    UpdateWindowTitle();
    AddRecentFile(documents_[index].path);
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
    ApplySyntax(documents_[index], true);
    AddRecentFile(documents_[index].path);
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
    DestroyWindow(documents_[index].gutter);
    documents_.erase(documents_.begin() + index);
    if (documents_.empty() && !closing_) {
        activeIndex_ = -1;
        NewDocument();
    } else if (!documents_.empty()) {
        ActivateDocument(std::min(index, static_cast<int>(documents_.size() - 1)));
    }
    InvalidateRect(tabs_, nullptr, TRUE);
    return true;
}

void App::ActivateDocument(int index) {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return;
    }
    activeIndex_ = index;
    for (int i = 0; i < static_cast<int>(documents_.size()); ++i) {
        ShowWindow(documents_[i].edit, i == index ? SW_SHOW : SW_HIDE);
        ShowWindow(documents_[i].gutter, i == index ? SW_SHOW : SW_HIDE);
    }
    SetFocus(documents_[index].edit);
    Layout();
    UpdateStatus();
    UpdateWindowTitle();
    InvalidateActiveGutter();
    InvalidateRect(tabs_, nullptr, TRUE);
}

void App::UpdateTabTitle(int index) {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return;
    }
    InvalidateRect(tabs_, nullptr, TRUE);
    if (index == activeIndex_) {
        UpdateWindowTitle();
    }
}

void App::UpdateStatus() {
    if (activeIndex_ < 0 || activeIndex_ >= static_cast<int>(documents_.size())) {
        statusWrapRect_ = {};
        statusLineEndingRect_ = {};
        statusEncodingRect_ = {};
        SetWindowTextW(status_, T(L"ready").c_str());
        return;
    }
    CHARRANGE range{};
    SendMessageW(documents_[activeIndex_].edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
    const LRESULT line = SendMessageW(documents_[activeIndex_].edit, EM_EXLINEFROMCHAR, 0, range.cpMin);
    const LRESULT lineStart = SendMessageW(documents_[activeIndex_].edit, EM_LINEINDEX, static_cast<WPARAM>(line), 0);
    std::wstring status = L"  " + LanguageName(documents_[activeIndex_].language) + L"  |  " + T(L"ln") + L" " + std::to_wstring(line + 1) + L", " + T(L"col") + L" " + std::to_wstring(range.cpMin - lineStart + 1);
    const long selectedChars = std::max<LONG>(0, range.cpMax - range.cpMin);
    if (selectedChars > 0) {
        const std::wstring selectedLabel = uiLanguage_ == UiLanguage::Zh ? L"选中" : L"Selected";
        const std::wstring charsLabel = uiLanguage_ == UiLanguage::Zh ? L"字符" : L"chars";
        status += L"  |  " + selectedLabel + L" " + std::to_wstring(selectedChars) + L" " + charsLabel;
    }
    const std::wstring wrapPrefix = status + L"  |  ";
    const std::wstring wrapText = wordWrap_ ? T(L"wrap") : T(L"no_wrap");
    status = wrapPrefix + wrapText;
    const std::wstring lineEndingPrefix = status + L"  |  ";
    const std::wstring lineEndingText = LineEndingName(documents_[activeIndex_].lineEnding);
    status = lineEndingPrefix + lineEndingText;
    const std::wstring encodingPrefix = status + L"  |  ";
    const std::wstring encodingText = EncodingName(documents_[activeIndex_].encoding);
    status = encodingPrefix + encodingText;
    if (documents_[activeIndex_].syntaxLimited) {
        status += L"  |  " + T(L"highlight_limited");
    }
    const int statusTextLength = GetWindowTextLengthW(documents_[activeIndex_].edit);
    const std::wstring text = statusTextLength <= kMaxHighlightedChars ? TextOf(documents_[activeIndex_].edit) : std::wstring{};
    auto matching = [](wchar_t ch) -> wchar_t {
        switch (ch) {
        case L'(': return L')';
        case L'[': return L']';
        case L'{': return L'}';
        case L')': return L'(';
        case L']': return L'[';
        case L'}': return L'{';
        default: return 0;
        }
    };
    long bracketPos = -1;
    wchar_t bracket = 0;
    if (!text.empty() && range.cpMin < static_cast<long>(text.size()) && matching(text[static_cast<size_t>(range.cpMin)])) {
        bracketPos = range.cpMin;
        bracket = text[static_cast<size_t>(range.cpMin)];
    } else if (!text.empty() && range.cpMin > 0 && matching(text[static_cast<size_t>(range.cpMin - 1)])) {
        bracketPos = range.cpMin - 1;
        bracket = text[static_cast<size_t>(range.cpMin - 1)];
    }
    if (bracket) {
        const wchar_t pair = matching(bracket);
        int depth = 0;
        bool found = false;
        if (bracket == L'(' || bracket == L'[' || bracket == L'{') {
            for (long i = bracketPos; i < static_cast<long>(text.size()); ++i) {
                if (text[static_cast<size_t>(i)] == bracket) ++depth;
                if (text[static_cast<size_t>(i)] == pair && --depth == 0) {
                    found = true;
                    break;
                }
            }
        } else {
            for (long i = bracketPos; i >= 0; --i) {
                if (text[static_cast<size_t>(i)] == bracket) ++depth;
                if (text[static_cast<size_t>(i)] == pair && --depth == 0) {
                    found = true;
                    break;
                }
            }
        }
        status += found ? L"  |  " + T(L"bracket_ok") : L"  |  " + T(L"bracket_missing");
    }
    if (documents_[activeIndex_].modified) {
        status += L"  |  " + T(L"modified");
    }
    SetWindowTextW(status_, status.c_str());
    UpdateStatusSegmentHitRect(statusWrapRect_, wrapPrefix, wrapText);
    UpdateStatusSegmentHitRect(statusLineEndingRect_, lineEndingPrefix, lineEndingText);
    UpdateStatusSegmentHitRect(statusEncodingRect_, encodingPrefix, encodingText);
}

void App::UpdateStatusSegmentHitRect(RECT& target, const std::wstring& prefix, const std::wstring& text) {
    target = {};
    HDC dc = GetDC(status_);
    if (!dc) {
        return;
    }
    HGDIOBJ oldFont = SelectObject(dc, uiFont_);
    SIZE prefixSize{};
    SIZE textSize{};
    GetTextExtentPoint32W(dc, prefix.c_str(), static_cast<int>(prefix.size()), &prefixSize);
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &textSize);
    if (oldFont) {
        SelectObject(dc, oldFont);
    }
    ReleaseDC(status_, dc);
    RECT rc{};
    GetClientRect(status_, &rc);
    target.left = std::max<LONG>(0, prefixSize.cx - 2);
    target.right = std::min(rc.right, prefixSize.cx + textSize.cx + 10);
    target.top = 0;
    target.bottom = rc.bottom;
}

void App::UpdateWindowTitle() {
    std::wstring title = T(L"app");
    if (activeIndex_ >= 0 && activeIndex_ < static_cast<int>(documents_.size())) {
        title = documents_[activeIndex_].title + (documents_[activeIndex_].modified ? L" *" : L"") + L" - " + T(L"app");
    }
    SetWindowTextW(hwnd_, title.c_str());
}

void App::AddRecentFile(const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    recentFiles_.erase(std::remove(recentFiles_.begin(), recentFiles_.end(), path), recentFiles_.end());
    recentFiles_.insert(recentFiles_.begin(), path);
    if (recentFiles_.size() > kMaxRecentFiles) {
        recentFiles_.resize(kMaxRecentFiles);
    }
    CreateMenus();
    SaveSettings();
}

std::wstring App::DisplayTitle(int index) const {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return {};
    }
    return documents_[index].title + (documents_[index].modified ? L" *" : L"");
}

void App::PaintTabBar(HDC dc) {
    RECT rc{};
    GetClientRect(tabs_, &rc);
    HBRUSH bg = CreateSolidBrush(theme_.chrome);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    for (int i = 0; i < static_cast<int>(documents_.size()); ++i) {
        RECT tabRc{i * kTabWidth, 0, (i + 1) * kTabWidth, rc.bottom};
        if (tabRc.left >= rc.right) {
            break;
        }
        tabRc.right = std::min(tabRc.right, rc.right);
        DrawTabItem(dc, i, tabRc);
    }
}

void App::DrawTabItem(HDC dc, int index, RECT rc) {
    if (index < 0 || index >= static_cast<int>(documents_.size())) {
        return;
    }
    const bool selected = index == activeIndex_;
    HBRUSH bg = CreateSolidBrush(selected ? theme_.background : theme_.chrome);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    SelectObject(dc, uiFont_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, selected ? theme_.foreground : theme_.lineNumber);

    RECT textRc = rc;
    textRc.left += 14;
    textRc.right -= 30;
    DrawTextW(dc, DisplayTitle(index).c_str(), -1, &textRc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

    RECT closeRc{rc.right - 24, rc.top + (rc.bottom - rc.top - kTabCloseSize) / 2, rc.right - 8, rc.top + (rc.bottom - rc.top + kTabCloseSize) / 2};
    HPEN closePen = CreatePen(PS_SOLID, 2, selected ? theme_.foreground : theme_.lineNumber);
    HGDIOBJ oldPen = SelectObject(dc, closePen);
    MoveToEx(dc, closeRc.left + 5, closeRc.top + 5, nullptr);
    LineTo(dc, closeRc.right - 5, closeRc.bottom - 5);
    MoveToEx(dc, closeRc.right - 5, closeRc.top + 5, nullptr);
    LineTo(dc, closeRc.left + 5, closeRc.bottom - 5);
    SelectObject(dc, oldPen);
    DeleteObject(closePen);
}

int App::HitTestTab(POINT pt) const {
    POINT local = pt;
    ScreenToClient(tabs_, &local);
    if (local.y < 0 || local.y >= kTabHeight || local.x < 0) {
        return -1;
    }
    const int index = local.x / kTabWidth;
    return index >= 0 && index < static_cast<int>(documents_.size()) ? index : -1;
}

int App::HitTestTabClose(POINT pt) const {
    POINT local = pt;
    ScreenToClient(tabs_, &local);
    for (int i = 0; i < static_cast<int>(documents_.size()); ++i) {
        RECT rc{i * kTabWidth, 0, (i + 1) * kTabWidth, kTabHeight};
        RECT closeRc{rc.right - 24, rc.top + (rc.bottom - rc.top - kTabCloseSize) / 2, rc.right - 8, rc.top + (rc.bottom - rc.top + kTabCloseSize) / 2};
        if (PtInRect(&closeRc, local)) {
            return i;
        }
    }
    return -1;
}

void App::CloseOtherDocuments(int index) {
    for (int i = static_cast<int>(documents_.size()) - 1; i >= 0; --i) {
        if (i != index && !CloseDocument(i)) {
            return;
        }
        if (i < index) {
            --index;
        }
    }
    ActivateDocument(std::max(0, std::min(index, static_cast<int>(documents_.size()) - 1)));
}

void App::CloseRightDocuments(int index) {
    for (int i = static_cast<int>(documents_.size()) - 1; i > index; --i) {
        if (!CloseDocument(i)) {
            return;
        }
    }
    ActivateDocument(std::max(0, std::min(index, static_cast<int>(documents_.size()) - 1)));
}

void App::CloseAllDocuments() {
    const bool wasClosing = closing_;
    closing_ = true;
    while (!documents_.empty()) {
        if (!CloseDocument(static_cast<int>(documents_.size()) - 1)) {
            closing_ = wasClosing;
            return;
        }
    }
    closing_ = wasClosing;
    if (!closing_) {
        NewDocument();
    }
}

void App::ActivateNextDocument(int direction) {
    if (documents_.empty()) {
        return;
    }
    int next = activeIndex_ + direction;
    if (next < 0) {
        next = static_cast<int>(documents_.size()) - 1;
    } else if (next >= static_cast<int>(documents_.size())) {
        next = 0;
    }
    ActivateDocument(next);
}

void App::ApplyAllEditorThemes() {
    for (Document& doc : documents_) {
        ApplyEditorTheme(doc.edit);
        ApplySyntax(doc, true);
        InvalidateRect(doc.gutter, nullptr, TRUE);
    }
    InvalidateRect(hwnd_, nullptr, TRUE);
    InvalidateRect(tabs_, nullptr, TRUE);
    InvalidateRect(status_, nullptr, TRUE);
}

void App::SetWordWrap(bool enabled) {
    wordWrap_ = enabled;
    for (Document& doc : documents_) {
        SendMessageW(doc.edit, EM_SETTARGETDEVICE, 0, wordWrap_ ? 0 : 1);
        ShowScrollBar(doc.edit, SB_HORZ, !wordWrap_);
        InvalidateRect(doc.edit, nullptr, TRUE);
        InvalidateRect(doc.gutter, nullptr, TRUE);
    }
    CreateMenus();
    UpdateStatus();
    SaveSettings();
}

void App::ToggleTheme() {
    darkTheme_ = !darkTheme_;
    theme_ = MakeTheme(darkTheme_);
    CreateMenus();
    ApplyAllEditorThemes();
    UpdateStatus();
    SaveSettings();
}

void App::ShowLineEndingMenu(POINT screenPt) {
    if (activeIndex_ < 0 || activeIndex_ >= static_cast<int>(documents_.size())) {
        return;
    }
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (documents_[activeIndex_].lineEnding == LineEnding::Lf ? MF_CHECKED : MF_UNCHECKED), kLineEndingBase + 0, L"LF");
    AppendMenuW(menu, MF_STRING | (documents_[activeIndex_].lineEnding == LineEnding::Crlf ? MF_CHECKED : MF_UNCHECKED), kLineEndingBase + 1, L"CRLF");
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

void App::ConvertActiveLineEnding(LineEnding lineEnding) {
    if (activeIndex_ < 0 || activeIndex_ >= static_cast<int>(documents_.size())) {
        return;
    }
    Document& doc = documents_[activeIndex_];
    if (doc.lineEnding == lineEnding) {
        return;
    }
    CHARRANGE saved{};
    SendMessageW(doc.edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&saved));
    SetText(doc.edit, NormalizeLineEndings(TextOf(doc.edit), lineEnding));
    SendMessageW(doc.edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&saved));
    doc.lineEnding = lineEnding;
    doc.modified = true;
    UpdateTabTitle(activeIndex_);
    UpdateStatus();
    UpdateWindowTitle();
    InvalidateRect(doc.edit, nullptr, TRUE);
    InvalidateRect(doc.gutter, nullptr, TRUE);
}

void App::ShowEncodingMenu(POINT screenPt) {
    if (activeIndex_ < 0 || activeIndex_ >= static_cast<int>(documents_.size())) {
        return;
    }
    HMENU menu = CreatePopupMenu();
    HMENU reopen = CreatePopupMenu();
    HMENU convert = CreatePopupMenu();
    const TextEncoding current = documents_[activeIndex_].encoding;
    for (size_t i = 0; i < kTextEncodings.size(); ++i) {
        const TextEncoding encoding = kTextEncodings[i];
        const UINT reopenId = kEncodingReopenBase + static_cast<UINT>(i);
        const UINT convertId = kEncodingConvertBase + static_cast<UINT>(i);
        const UINT checked = encoding == current ? MF_CHECKED : MF_UNCHECKED;
        AppendMenuW(reopen, MF_STRING | checked, reopenId, EncodingName(encoding).c_str());
        AppendMenuW(convert, MF_STRING | checked, convertId, EncodingName(encoding).c_str());
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(reopen), T(L"reopen_with_encoding").c_str());
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(convert), T(L"convert_to_encoding").c_str());
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

void App::ReopenActiveWithEncoding(TextEncoding encoding) {
    if (activeIndex_ < 0 || activeIndex_ >= static_cast<int>(documents_.size())) {
        return;
    }
    Document& doc = documents_[activeIndex_];
    if (doc.path.empty()) {
        MessageBoxW(hwnd_, T(L"encoding_need_file").c_str(), T(L"app").c_str(), MB_ICONINFORMATION);
        return;
    }
    if (doc.modified) {
        const int result = MessageBoxW(hwnd_, T(L"encoding_discard_changes").c_str(), T(L"app").c_str(), MB_OKCANCEL | MB_ICONQUESTION);
        if (result != IDOK) {
            return;
        }
    }
    std::ifstream file(doc.path, std::ios::binary);
    if (!file) {
        MessageBoxW(hwnd_, T(L"error_open").c_str(), T(L"app").c_str(), MB_ICONERROR);
        return;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    TextEncoding actual = encoding;
    std::optional<std::wstring> decoded = DecodeFileBytes(buffer.str(), encoding, actual);
    if (!decoded) {
        MessageBoxW(hwnd_, T(L"error_encoding").c_str(), T(L"app").c_str(), MB_ICONERROR);
        return;
    }
    SetText(doc.edit, *decoded);
    doc.encoding = actual;
    doc.modified = false;
    ApplySyntax(doc, true);
    UpdateTabTitle(activeIndex_);
    UpdateStatus();
    UpdateWindowTitle();
}

void App::ConvertActiveToEncoding(TextEncoding encoding) {
    if (activeIndex_ < 0 || activeIndex_ >= static_cast<int>(documents_.size())) {
        return;
    }
    const TextEncoding previous = documents_[activeIndex_].encoding;
    documents_[activeIndex_].encoding = encoding;
    const bool saved = documents_[activeIndex_].path.empty() ? SaveDocumentAs(activeIndex_) : SaveDocument(activeIndex_);
    if (!saved) {
        documents_[activeIndex_].encoding = previous;
    }
    UpdateStatus();
}

void App::PaintGutter(HWND gutter, HDC dc) {
    RECT rc{};
    GetClientRect(gutter, &rc);
    HBRUSH bg = CreateSolidBrush(theme_.chrome);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, theme_.border);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, rc.right - 1, 0, nullptr);
    LineTo(dc, rc.right - 1, rc.bottom);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    int docIndex = -1;
    for (int i = 0; i < static_cast<int>(documents_.size()); ++i) {
        if (documents_[i].gutter == gutter) {
            docIndex = i;
            break;
        }
    }
    if (docIndex < 0) {
        return;
    }

    HWND edit = documents_[docIndex].edit;
    SelectObject(dc, editorFont_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, theme_.lineNumber);

    const std::wstring text = TextOf(edit);
    std::vector<long> logicalLineStarts;
    logicalLineStarts.reserve(256);
    logicalLineStarts.push_back(0);
    long richTextPos = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n') {
                ++i;
            }
            logicalLineStarts.push_back(richTextPos + 1);
            ++richTextPos;
        } else if (text[i] == L'\n') {
            logicalLineStarts.push_back(richTextPos + 1);
            ++richTextPos;
        } else {
            ++richTextPos;
        }
    }

    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    const int lineHeight = std::max<int>(
        tm.tmHeight,
        MulDiv(kEditorLineSpacingTwips, GetDeviceCaps(dc, LOGPIXELSY), 1440));

    POINT topPoint{2, 0};
    const LRESULT firstChar = SendMessageW(edit, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&topPoint));
    auto firstIt = std::upper_bound(logicalLineStarts.begin(), logicalLineStarts.end(), static_cast<long>(std::max<LRESULT>(0, firstChar)));
    int firstLine = static_cast<int>(firstIt == logicalLineStarts.begin() ? 0 : std::distance(logicalLineStarts.begin(), firstIt) - 1);
    firstLine = std::max(0, firstLine - 1);

    for (int logicalLine = firstLine; logicalLine < static_cast<int>(logicalLineStarts.size()); ++logicalLine) {
        const long start = logicalLineStarts[static_cast<size_t>(logicalLine)];
        POINTL pos{};
        SendMessageW(edit, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&pos), start);
        if (pos.y > rc.bottom) {
            break;
        }
        if (pos.y + lineHeight < 0) {
            continue;
        }

        std::wstring number = std::to_wstring(logicalLine + 1);
        SIZE numberSize{};
        GetTextExtentPoint32W(dc, number.c_str(), static_cast<int>(number.size()), &numberSize);
        const int y = pos.y + std::max<int>(0, (lineHeight - tm.tmHeight) / 2) + kGutterBaselineOffset;
        TextOutW(dc, std::max<LONG>(0, rc.right - 8 - numberSize.cx), y, number.c_str(), static_cast<int>(number.size()));
    }
}

void App::InvalidateActiveGutter() {
    if (activeIndex_ >= 0 && activeIndex_ < static_cast<int>(documents_.size())) {
        InvalidateRect(documents_[activeIndex_].gutter, nullptr, TRUE);
    }
}

void App::InsertAutoIndent(HWND edit) {
    CHARRANGE sel{};
    SendMessageW(edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&sel));
    std::wstring text = TextOf(edit);
    long lineStart = std::min<long>(sel.cpMin, static_cast<long>(text.size()));
    while (lineStart > 0) {
        const wchar_t previous = text[static_cast<size_t>(lineStart - 1)];
        if (previous == L'\r' || previous == L'\n') {
            break;
        }
        --lineStart;
    }

    std::wstring indent = L"\r";
    for (long i = lineStart; i < sel.cpMin && i < static_cast<long>(text.size()); ++i) {
        if (text[static_cast<size_t>(i)] == L' ' || text[static_cast<size_t>(i)] == L'\t') {
            indent.push_back(text[static_cast<size_t>(i)]);
        } else {
            break;
        }
    }
    if (sel.cpMin > 0 && sel.cpMin <= static_cast<long>(text.size()) && text[static_cast<size_t>(sel.cpMin - 1)] == L'{') {
        indent += L"    ";
    }
    SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(indent.c_str()));
}

void App::ApplySyntax(Document& doc, bool force) {
    if (applyingStyle_) {
        return;
    }
    const int textLength = GetWindowTextLengthW(doc.edit);
    doc.syntaxLimited = textLength > kMaxHighlightedChars;
    if (doc.syntaxLimited && !force) {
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
    base.yHeight = kEditorFontTwips;
    wcscpy_s(base.szFaceName, L"Cascadia Mono");
    SendMessageW(doc.edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&base));
    ApplyEditorParagraphFormat(doc.edit);

    const std::vector<long> richPositions = BuildRichEditPositionMap(text);
    for (const TextSpan& span : spans) {
        if (span.start < 0 || span.end <= span.start ||
            static_cast<size_t>(span.end) >= richPositions.size() ||
            static_cast<size_t>(span.start) >= richPositions.size()) {
            continue;
        }
        CHARRANGE range{
            richPositions[static_cast<size_t>(span.start)],
            richPositions[static_cast<size_t>(span.end)]
        };
        if (range.cpMax <= range.cpMin) {
            continue;
        }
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
    InvalidateRect(doc.gutter, nullptr, TRUE);
    applyingStyle_ = false;
    doc.pendingSyntax = false;
}

void App::ScheduleSyntax(Document& doc) {
    doc.pendingSyntax = true;
    SetTimer(hwnd_, kSyntaxTimer, 180, nullptr);
}

void App::ApplyPendingSyntax() {
    KillTimer(hwnd_, kSyntaxTimer);
    for (Document& doc : documents_) {
        if (doc.pendingSyntax) {
            ApplySyntax(doc);
        }
    }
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
            ScheduleSyntax(documents_[i]);
            UpdateStatus();
            UpdateWindowTitle();
            InvalidateRect(documents_[i].gutter, nullptr, TRUE);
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
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(edit, text.data(), static_cast<int>(text.size()));
    text.resize(static_cast<size_t>(length));
    return text;
}

void App::SetText(HWND edit, const std::wstring& text) {
    applyingStyle_ = true;
    SetWindowTextW(edit, text.c_str());
    SendMessageW(edit, EM_SETSEL, 0, -1);
    ApplyEditorParagraphFormat(edit);
    SendMessageW(edit, EM_SETSEL, 0, 0);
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
        case VK_PRIOR:
            SendMessageW(hwnd_, WM_COMMAND, ID_TAB_PREV, 0);
            return 0;
        case VK_NEXT:
            SendMessageW(hwnd_, WM_COMMAND, ID_TAB_NEXT, 0);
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
    case WM_TIMER:
        if (wp == kSyntaxTimer) {
            ApplyPendingSyntax();
            return 0;
        }
        break;
    case WM_DROPFILES:
        OpenDroppedFiles(reinterpret_cast<HDROP>(wp));
        return 0;
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wp) == tabs_) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, ID_FILE_CLOSE, T(L"close_plain").c_str());
            AppendMenuW(menu, MF_STRING, ID_FILE_CLOSE_OTHER, T(L"close_other").c_str());
            AppendMenuW(menu, MF_STRING, ID_FILE_CLOSE_RIGHT, T(L"close_right").c_str());
            AppendMenuW(menu, MF_STRING, ID_FILE_CLOSE_ALL, T(L"close_all").c_str());
            TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
            DestroyMenu(menu);
            return 0;
        }
        break;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, theme_.foreground);
        SetBkColor(dc, theme_.chrome);
        static COLORREF brushColor = RGB(255, 0, 255);
        static HBRUSH brush = nullptr;
        if (!brush || brushColor != theme_.chrome) {
            if (brush) {
                DeleteObject(brush);
            }
            brushColor = theme_.chrome;
            brush = CreateSolidBrush(theme_.chrome);
        }
        return reinterpret_cast<LRESULT>(brush);
    }
    case WM_NOTIFY: {
        const NMHDR* header = reinterpret_cast<const NMHDR*>(lp);
        if (header && header->code == EN_SELCHANGE && activeIndex_ >= 0 &&
            activeIndex_ < static_cast<int>(documents_.size()) &&
            header->hwndFrom == documents_[activeIndex_].edit) {
            UpdateStatus();
            return 0;
        }
        break;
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
        if (LOWORD(wp) >= kRecentBase && LOWORD(wp) < kRecentBase + kMaxRecentFiles) {
            const int index = static_cast<int>(LOWORD(wp) - kRecentBase);
            if (index >= 0 && index < static_cast<int>(recentFiles_.size())) {
                if (!OpenDocument(recentFiles_[index])) {
                    recentFiles_.erase(recentFiles_.begin() + index);
                    CreateMenus();
                    SaveSettings();
                }
            }
            return 0;
        }
        if (LOWORD(wp) >= kEncodingReopenBase && LOWORD(wp) < kEncodingReopenBase + kTextEncodings.size()) {
            const size_t index = static_cast<size_t>(LOWORD(wp) - kEncodingReopenBase);
            ReopenActiveWithEncoding(kTextEncodings[index]);
            return 0;
        }
        if (LOWORD(wp) >= kEncodingConvertBase && LOWORD(wp) < kEncodingConvertBase + kTextEncodings.size()) {
            const size_t index = static_cast<size_t>(LOWORD(wp) - kEncodingConvertBase);
            ConvertActiveToEncoding(kTextEncodings[index]);
            return 0;
        }
        if (LOWORD(wp) >= kLineEndingBase && LOWORD(wp) < kLineEndingBase + 2) {
            ConvertActiveLineEnding(LOWORD(wp) == kLineEndingBase ? LineEnding::Lf : LineEnding::Crlf);
            return 0;
        }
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
        case ID_FILE_CLOSE_OTHER:
            CloseOtherDocuments(activeIndex_);
            return 0;
        case ID_FILE_CLOSE_RIGHT:
            CloseRightDocuments(activeIndex_);
            return 0;
        case ID_FILE_CLOSE_ALL:
            CloseAllDocuments();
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
        case ID_VIEW_WORD_WRAP:
            SetWordWrap(!wordWrap_);
            return 0;
        case ID_VIEW_TOGGLE_THEME:
            ToggleTheme();
            return 0;
        case ID_TAB_PREV:
            ActivateNextDocument(-1);
            return 0;
        case ID_TAB_NEXT:
            ActivateNextDocument(1);
            return 0;
        case ID_VIEW_TOGGLE_LANGUAGE:
        {
            uiLanguage_ = uiLanguage_ == UiLanguage::Zh ? UiLanguage::En : UiLanguage::Zh;
            CreateMenus();
            for (int i = 0; i < static_cast<int>(documents_.size()); ++i) {
                if (documents_[i].path.empty() && (documents_[i].title == L"Untitled" || documents_[i].title == L"未命名" || documents_[i].title == T(L"untitled"))) {
                    documents_[i].title = T(L"untitled");
                    UpdateTabTitle(i);
                }
            }
            UpdateStatus();
            DrawMenuBar(hwnd_);
            SaveSettings();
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
        SaveSettings();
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
