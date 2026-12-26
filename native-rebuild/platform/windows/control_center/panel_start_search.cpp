#include "platform/windows/control_center/panel_start_search.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <wincodec.h>
#include <oledb.h>
#include <oledberr.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <initializer_list>
#include <memory>
#include <queue>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {

using Microsoft::WRL::ComPtr;
constexpr int kIconSide = 96;
constexpr std::size_t kMaxTokens = 8;
constexpr std::size_t kMaxScanEntries = 1500;
constexpr int kMaxScanDepth = 2;

struct ShellString {
    PWSTR value = nullptr;
    ~ShellString() { CoTaskMemFree(value); }
};

struct ComScope {
    bool shouldUninit = false;
    bool ok = false;
    explicit ComScope(DWORD init = COINIT_MULTITHREADED) {
        const HRESULT hr = CoInitializeEx(nullptr, init);
        if (SUCCEEDED(hr)) {
            shouldUninit = true;
            ok = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            ok = true;
        }
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    ~ComScope() {
        if (shouldUninit) CoUninitialize();
    }
};

bool IsSpace(wchar_t ch) {
    return ch == L'\u3000' || std::iswspace(static_cast<wint_t>(ch)) != 0;
}

std::wstring_view TrimView(std::wstring_view text) {
    while (!text.empty() && IsSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && IsSpace(text.back())) text.remove_suffix(1);
    return text;
}

std::vector<std::wstring_view> SplitTokens(std::wstring_view query) {
    std::vector<std::wstring_view> tokens;
    std::size_t i = 0;
    while (i < query.size() && tokens.size() < kMaxTokens) {
        while (i < query.size() && IsSpace(query[i])) ++i;
        if (i >= query.size()) break;
        const std::size_t start = i;
        while (i < query.size() && !IsSpace(query[i])) ++i;
        tokens.push_back(query.substr(start, i - start));
    }
    return tokens;
}

std::wstring NormalizeLower(std::wstring_view text) {
    if (text.empty()) return {};
    if (text.size() <= 4096) {
        const int srcLen = static_cast<int>(text.size());
        const int needed = LCMapStringEx(LOCALE_NAME_INVARIANT,
                                         LCMAP_LOWERCASE | LCMAP_HALFWIDTH,
                                         text.data(), srcLen, nullptr, 0,
                                         nullptr, nullptr, 0);
        if (needed > 0) {
            std::wstring out(static_cast<std::size_t>(needed), L'\0');
            const int written = LCMapStringEx(LOCALE_NAME_INVARIANT,
                                              LCMAP_LOWERCASE | LCMAP_HALFWIDTH,
                                              text.data(), srcLen, out.data(), needed,
                                              nullptr, nullptr, 0);
            if (written > 0) {
                out.resize(static_cast<std::size_t>(written));
                return out;
            }
        }
    }
    std::wstring fallback(text);
    for (auto& ch : fallback) {
        ch = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch)));
    }
    return fallback;
}

std::wstring_view ExtractFileName(std::wstring_view path) {
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring_view::npos ? path : path.substr(slash + 1);
}

bool EndsWithIgnoreCase(std::wstring_view text, std::wstring_view suffix) {
    if (text.size() < suffix.size()) return false;
    const auto tail = text.substr(text.size() - suffix.size());
    return CompareStringOrdinal(tail.data(), static_cast<int>(tail.size()),
                                suffix.data(), static_cast<int>(suffix.size()),
                                TRUE) == CSTR_EQUAL;
}

std::wstring_view ExtractFileStem(std::wstring_view filePath) {
    const auto leaf = ExtractFileName(filePath);
    const auto dot = leaf.rfind(L'.');
    if (dot != std::wstring_view::npos && dot > 0) return leaf.substr(0, dot);
    return leaf;
}

std::wstring_view ExtractIdLeaf(std::wstring_view id) {
    const auto sep = id.find_last_of(L"\\/!");
    auto leaf = sep == std::wstring_view::npos ? id : id.substr(sep + 1);
    if (leaf.size() > 4 && (EndsWithIgnoreCase(leaf, L".exe") || EndsWithIgnoreCase(leaf, L".lnk"))) {
        leaf.remove_suffix(4);
    }
    return leaf;
}

// Standard GB2312 Level-1 Hanzi pinyin initial boundaries (sorted ascending; excludes i/u/v).
struct PinyinRange {
    std::uint16_t start;
    char initial;
};

constexpr std::array<PinyinRange, 23> kGb2312Initials{{
    {0xB0A1, 'a'},
    {0xB0C5, 'b'},
    {0xB2C1, 'c'},
    {0xB4EE, 'd'},
    {0xB6EA, 'e'},
    {0xB7A2, 'f'},
    {0xB8C1, 'g'},
    {0xB9FE, 'h'},
    {0xBBF7, 'j'},
    {0xBFA6, 'k'},
    {0xC0AC, 'l'},
    {0xC2E8, 'm'},
    {0xC4C3, 'n'},
    {0xC5B6, 'o'},
    {0xC5BE, 'p'},
    {0xC6DA, 'q'},
    {0xC8BB, 'r'},
    {0xC8F6, 's'},
    {0xCBFA, 't'},
    {0xCDDA, 'w'},
    {0xCEF4, 'x'},
    {0xD1B9, 'y'},
    {0xD4D1, 'z'},
}};

// Small supplement for frequent Level-2 Hanzi seen in Windows application names.
struct CharInitial {
    wchar_t ch;
    char initial;
};

constexpr std::array<CharInitial, 22> kExtraInitials{{
    {L'浏', 'l'},
    {L'哔', 'b'},
    {L'喵', 'm'},
    {L'咪', 'm'},
    {L'嗨', 'h'},
    {L'嘀', 'd'},
    {L'嘟', 'd'},
    {L'逍', 'x'},
    {L'遨', 'a'},
    {L'魅', 'm'},
    {L'炫', 'x'},
    {L'睿', 'r'},
    {L'茗', 'm'},
    {L'鑫', 'x'},
    {L'麒', 'q'},
    {L'麟', 'l'},
    {L'鲲', 'k'},
    {L'鹏', 'p'},
    {L'曜', 'y'},
    {L'奕', 'y'},
    {L'宸', 'c'},
    {L'岚', 'l'},
}};

// Common full-pinyin stems for popular Windows / Chinese software titles.
struct FullPinyinEntry {
    const wchar_t* han;
    const wchar_t* pinyin;
};

constexpr std::array<FullPinyinEntry, 44> kCommonFullPinyin{{
    {L"微信", L"weixin"},
    {L"计算器", L"jisuanqi"},
    {L"记事本", L"jishiben"},
    {L"腾讯会议", L"tengxunhuiyi"},
    {L"腾讯", L"tengxun"},
    {L"会议", L"huiyi"},
    {L"网易云音乐", L"wangyiyunyinyue"},
    {L"网易云", L"wangyiyun"},
    {L"网易", L"wangyi"},
    {L"音乐", L"yinyue"},
    {L"控制面板", L"kongzhimianban"},
    {L"终端", L"zhongduan"},
    {L"浏览器", L"liulanqi"},
    {L"文件资源管理器", L"wenjianziyuanguanliqi"},
    {L"资源管理器", L"ziyuanguanliqi"},
    {L"任务管理器", L"renwuguanliqi"},
    {L"管理器", L"guanliqi"},
    {L"设置", L"shezhi"},
    {L"画图", L"huatu"},
    {L"截图", L"jietu"},
    {L"截屏", L"jieping"},
    {L"录屏", L"luping"},
    {L"钉钉", L"dingding"},
    {L"飞书", L"feishu"},
    {L"哔哩哔哩", L"bilibili"},
    {L"剪映", L"jianying"},
    {L"百度网盘", L"baiduwangpan"},
    {L"网盘", L"wangpan"},
    {L"日历", L"rili"},
    {L"闹钟", L"naozhong"},
    {L"天气", L"tianqi"},
    {L"相机", L"xiangji"},
    {L"相册", L"xiangce"},
    {L"照片", L"zhaopian"},
    {L"邮件", L"youjian"},
    {L"应用商店", L"yingyongshangdian"},
    {L"商店", L"shangdian"},
    {L"便签", L"bianqian"},
    {L"翻译", L"fanyi"},
    {L"词典", L"cidian"},
    {L"搜索", L"sousuo"},
    {L"下载", L"xiazai"},
    {L"视频", L"shipin"},
    {L"输入法", L"shurufa"},
}};

char LookupExtraInitial(wchar_t ch) {
    for (const auto& entry : kExtraInitials) {
        if (entry.ch == ch) return entry.initial;
    }
    return '\0';
}

char CjkPinyinInitial(wchar_t ch) {
    if (const char extra = LookupExtraInitial(ch); extra != '\0') return extra;
    char mb[4]{};
    BOOL usedDefault = FALSE;
    const int len = WideCharToMultiByte(936, WC_NO_BEST_FIT_CHARS, &ch, 1,
                                        mb, static_cast<int>(sizeof(mb)),
                                        nullptr, &usedDefault);
    if (len != 2 || usedDefault) return '\0';
    const std::uint16_t code = static_cast<std::uint16_t>(
        (static_cast<unsigned char>(mb[0]) << 8) |
        static_cast<unsigned char>(mb[1]));
    if (code < 0xB0A1 || code > 0xD7F9) return '\0';
    char result = '\0';
    for (const auto& range : kGb2312Initials) {
        if (code >= range.start) {
            result = range.initial;
        } else {
            break;
        }
    }
    return result;
}

bool IsAsciiAlphaNum(wchar_t ch) {
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9');
}

bool IsAsciiLower(wchar_t ch) {
    return ch >= L'a' && ch <= L'z';
}

bool IsAsciiUpper(wchar_t ch) {
    return ch >= L'A' && ch <= L'Z';
}

bool IsAsciiDigit(wchar_t ch) {
    return ch >= L'0' && ch <= L'9';
}

bool IsDelimiter(wchar_t ch) {
    return IsSpace(ch) || ch == L'-' || ch == L'_' || ch == L'.' || ch == L'\\' || ch == L'/' || ch == L'!';
}

bool IsCjk(wchar_t ch) {
    return ch >= 0x4E00 && ch <= 0x9FFF;
}

bool IsWordBoundary(std::wstring_view raw, std::size_t index) {
    if (index == 0) return true;
    if (index >= raw.size()) return false;
    const wchar_t prev = raw[index - 1];
    const wchar_t curr = raw[index];
    if (IsDelimiter(prev)) return true;
    if ((IsAsciiLower(prev) || IsAsciiDigit(prev)) && IsAsciiUpper(curr)) return true;
    if ((IsCjk(prev) && IsAsciiAlphaNum(curr)) || (IsAsciiAlphaNum(prev) && IsCjk(curr))) return true;
    return false;
}

std::wstring BuildPinyinInitials(std::wstring_view normalized, bool& hasCjk) {
    hasCjk = false;
    std::wstring out;
    out.reserve(normalized.size());
    for (const wchar_t ch : normalized) {
        if (ch >= 0x4E00 && ch <= 0x9FFF) {
            hasCjk = true;
            const char init = CjkPinyinInitial(ch);
            if (init != '\0') out.push_back(static_cast<wchar_t>(init));
        } else if (IsAsciiAlphaNum(ch)) {
            out.push_back(ch);
        }
    }
    return out;
}

std::wstring BuildFullPinyin(std::wstring_view raw, bool hasCjk) {
    if (!hasCjk) return {};
    std::wstring out;
    out.reserve(raw.size() * 4);
    bool matchedAny = false;
    std::size_t pos = 0;
    while (pos < raw.size()) {
        bool hit = false;
        for (const auto& entry : kCommonFullPinyin) {
            const std::size_t len = std::wcslen(entry.han);
            if (pos + len <= raw.size() && raw.substr(pos, len) == entry.han) {
                out.append(entry.pinyin);
                pos += len;
                hit = true;
                matchedAny = true;
                break;
            }
        }
        if (hit) continue;
        const wchar_t ch = raw[pos];
        if (IsAsciiAlphaNum(ch)) {
            out.push_back(static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch))));
        } else if (ch >= 0x4E00 && ch <= 0x9FFF) {
            const char init = CjkPinyinInitial(ch);
            if (init != '\0') out.push_back(static_cast<wchar_t>(init));
        }
        ++pos;
    }
    return matchedAny ? out : std::wstring{};
}

int FindNlsAt(std::wstring_view haystack, std::wstring_view needle, std::size_t offset, int& foundLen) {
    foundLen = 0;
    if (needle.empty() || offset >= haystack.size() || needle.size() > 32768) return -1;
    const auto sub = haystack.substr(offset);
    if (sub.empty() || sub.size() > 32768) return -1;
    const int pos = FindNLSStringEx(LOCALE_NAME_INVARIANT,
                                    FIND_FROMSTART | NORM_IGNORECASE | NORM_IGNOREWIDTH | NORM_IGNORENONSPACE,
                                    sub.data(), static_cast<int>(sub.size()),
                                    needle.data(), static_cast<int>(needle.size()),
                                    &foundLen, nullptr, nullptr, 0);
    if (pos < 0) return -1;
    return static_cast<int>(offset) + pos;
}

int ScoreSubsequence(std::wstring_view tokenNorm, std::wstring_view rawCand, std::wstring_view normCand) {
    if (tokenNorm.size() < 2 || tokenNorm.size() > normCand.size()) return 0;
    // First pass: pure word-start acronym match (e.g. "vsc" -> "Visual Studio Code").
    std::size_t ti = 0;
    for (std::size_t ci = 0; ci < normCand.size() && ti < tokenNorm.size(); ++ci) {
        if (ci < rawCand.size() && IsWordBoundary(rawCand, ci) && normCand[ci] == tokenNorm[ti]) {
            ++ti;
        }
    }
    if (ti == tokenNorm.size()) {
        return 350 + std::min(50, static_cast<int>(tokenNorm.size()) * 10);
    }

    // Second pass: general ordered subsequence with bonus for matched word starts.
    ti = 0;
    int boundaryHits = 0;
    for (std::size_t ci = 0; ci < normCand.size() && ti < tokenNorm.size(); ++ci) {
        if (normCand[ci] == tokenNorm[ti]) {
            if (ci < rawCand.size() && IsWordBoundary(rawCand, ci)) ++boundaryHits;
            ++ti;
        }
    }
    if (ti == tokenNorm.size()) {
        return 350 + std::min(30, boundaryHits * 8);
    }
    return 0;
}

bool IsAsciiOnly(std::wstring_view text) {
    for (const wchar_t ch : text) {
        if (ch > 0x7F) return false;
    }
    return true;
}

int ScoreTokenAgainstCandidate(std::wstring_view tokenNorm,
                               std::wstring_view rawCand,
                               std::wstring_view normCand) {
    if (rawCand.empty() || normCand.empty()) return 0;
    int best = 0;

    // 1. Exact / prefix / word-boundary / substring match via FindNLSStringEx.
    int foundLen = 0;
    std::size_t searchOffset = 0;
    while (searchOffset < normCand.size()) {
        const int pos = FindNlsAt(normCand, tokenNorm, searchOffset, foundLen);
        if (pos < 0) break;
        const auto upos = static_cast<std::size_t>(pos);
        if (upos == 0 && foundLen == static_cast<int>(normCand.size())) {
            best = std::max(best, 1200);
            break;
        }
        if (upos == 0) {
            best = std::max(best, 1000);
        } else if (upos < rawCand.size() && IsWordBoundary(rawCand, upos)) {
            best = std::max(best, 750);
        } else {
            best = std::max(best, 550);
        }
        if (best >= 750) break;
        searchOffset = upos + 1;
    }

    // 2. Pinyin initials & common full-pinyin stems (when token is ASCII).
    if (IsAsciiOnly(tokenNorm)) {
        bool hasCjk = false;
        const std::wstring initials = BuildPinyinInitials(normCand, hasCjk);
        if (hasCjk && !initials.empty()) {
            const auto pos = initials.find(tokenNorm);
            if (pos == 0) {
                best = std::max(best, 650);
            } else if (pos != std::wstring::npos) {
                best = std::max(best, 450);
            }
        }
        if (hasCjk && best < 1000) {
            const std::wstring fullPinyin = BuildFullPinyin(rawCand, hasCjk);
            if (!fullPinyin.empty()) {
                if (fullPinyin == tokenNorm) {
                    best = std::max(best, 1100);
                } else {
                    const auto pos = fullPinyin.find(tokenNorm);
                    if (pos == 0) {
                        best = std::max(best, 850);
                    } else if (pos != std::wstring::npos) {
                        best = std::max(best, 550);
                    }
                }
            }
        }
    }

    // 3. Acronym / ordered subsequence match.
    if (best < 400) {
        best = std::max(best, ScoreSubsequence(tokenNorm, rawCand, normCand));
    }

    return best;
}

bool HasBlockedExtension(std::wstring_view path, std::initializer_list<const wchar_t*> extensions) {
    for (const auto* ext : extensions) {
        if (EndsWithIgnoreCase(path, ext)) return true;
    }
    return false;
}

// Refuse device paths, UNC, streams, relative components and implicit Win32 trimming.
bool LocalPath(std::wstring path, bool directory, bool requireVisible = false) {
    if (directory && path.size() > 3 && path.back() == L'\\') path.pop_back();
    if (path.size() < 3 || path.size() >= MAX_PATH || path[1] != L':' || path[2] != L'\\' ||
        !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path.find_first_of(L"/:\"<>|*?", 2) != std::wstring::npos ||
        std::any_of(path.begin(), path.end(), [](wchar_t ch) { return ch < L' '; })) {
        return false;
    }
    const wchar_t root[]{path[0], L':', L'\\', L'\0'};
    if (GetDriveTypeW(root) != DRIVE_FIXED) return false;
    if (path.size() == 3) return directory;
    for (std::size_t from = 3; ; ) {
        auto end = path.find(L'\\', from);
        if (end == std::wstring::npos) end = path.size();
        if (from == end || path[end - 1] == L'.' || path[end - 1] == L' ') return false;
        const bool last = end == path.size();
        if (!last) path[end] = L'\0';
        const auto attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES ||
            (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DEVICE))) {
            return false;
        }
        if (last) {
            if (requireVisible && (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) return false;
            return ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory;
        }
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
        path[end] = L'\\';
        from = end + 1;
    }
}

std::wstring KnownPath(REFKNOWNFOLDERID folder) {
    ShellString path;
    if (FAILED(SHGetKnownFolderPath(folder, KF_FLAG_DONT_VERIFY, nullptr, &path.value)) || !path.value) {
        return {};
    }
    return path.value;
}

std::wstring EscapeSearchLike(std::wstring_view input) {
    std::wstring escaped;
    escaped.reserve(input.size() + 8);
    for (const wchar_t ch : input) {
        if (ch < L' ') continue;
        switch (ch) {
            case L'\'':
                escaped.append(L"''");
                break;
            case L'%':
                escaped.append(L"[%]");
                break;
            case L'_':
                escaped.append(L"[_]");
                break;
            case L'[':
                escaped.append(L"[[]");
                break;
            default:
                escaped.push_back(ch);
                break;
        }
    }
    return escaped;
}

void QuerySystemIndex(std::wstring_view trimmedQuery,
                      std::size_t maxResults,
                      std::unordered_set<std::wstring>& seen,
                      std::vector<StartFileResult>& results) {
    const std::wstring escaped = EscapeSearchLike(trimmedQuery);
    if (escaped.empty()) return;

    CLSID clsid{};
    if (FAILED(CLSIDFromProgID(L"Search.CollatorDSO", &clsid))) return;

    ComPtr<IDBInitialize> dbInit;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dbInit))) || !dbInit) {
        return;
    }
    if (FAILED(dbInit->Initialize())) return;
    struct DbUninitGuard {
        IDBInitialize* init = nullptr;
        ~DbUninitGuard() {
            if (init) init->Uninitialize();
        }
    } dbGuard{dbInit.Get()};

    ComPtr<IDBCreateSession> createSession;
    if (FAILED(dbInit.As(&createSession)) || !createSession) return;

    ComPtr<IUnknown> sessionUnknown;
    if (FAILED(createSession->CreateSession(nullptr, IID_IDBCreateCommand, &sessionUnknown)) || !sessionUnknown) {
        return;
    }
    ComPtr<IDBCreateCommand> createCommand;
    if (FAILED(sessionUnknown.As(&createCommand)) || !createCommand) return;

    ComPtr<IUnknown> commandUnknown;
    if (FAILED(createCommand->CreateCommand(nullptr, IID_ICommandText, &commandUnknown)) || !commandUnknown) {
        return;
    }
    ComPtr<ICommandText> commandText;
    if (FAILED(commandUnknown.As(&commandText)) || !commandText) return;

    const std::size_t topLimit = std::min<std::size_t>(std::max<std::size_t>(maxResults * 3, maxResults), 150);
    std::wstring sql = L"SELECT TOP ";
    sql.append(std::to_wstring(topLimit));
    sql.append(L" System.ItemPathDisplay, System.ItemNameDisplay FROM SystemIndex "
               L"WHERE SCOPE='file:' AND System.ItemNameDisplay LIKE '%");
    sql.append(escaped);
    sql.append(L"%' ORDER BY System.DateModified DESC");

    if (FAILED(commandText->SetCommandText(DBGUID_DEFAULT, sql.c_str()))) return;

    ComPtr<IUnknown> rowsetUnknown;
    if (FAILED(commandText->Execute(nullptr, IID_IRowset, nullptr, nullptr, &rowsetUnknown)) || !rowsetUnknown) {
        return;
    }
    ComPtr<IRowset> rowset;
    if (FAILED(rowsetUnknown.As(&rowset)) || !rowset) return;

    ComPtr<IAccessor> accessor;
    if (FAILED(rowset.As(&accessor)) || !accessor) return;

    struct SearchRow {
        DBSTATUS pathStatus;
        DBSTATUS nameStatus;
        wchar_t path[520];
        wchar_t name[260];
    };

    std::array<DBBINDING, 2> bindings{};
    bindings[0].iOrdinal = 1;
    bindings[0].obValue = offsetof(SearchRow, path);
    bindings[0].obStatus = offsetof(SearchRow, pathStatus);
    bindings[0].dwPart = DBPART_VALUE | DBPART_STATUS;
    bindings[0].dwMemOwner = DBMEMOWNER_CLIENTOWNED;
    bindings[0].eParamIO = DBPARAMIO_NOTPARAM;
    bindings[0].cbMaxLen = sizeof(SearchRow::path);
    bindings[0].wType = DBTYPE_WSTR;

    bindings[1].iOrdinal = 2;
    bindings[1].obValue = offsetof(SearchRow, name);
    bindings[1].obStatus = offsetof(SearchRow, nameStatus);
    bindings[1].dwPart = DBPART_VALUE | DBPART_STATUS;
    bindings[1].dwMemOwner = DBMEMOWNER_CLIENTOWNED;
    bindings[1].eParamIO = DBPARAMIO_NOTPARAM;
    bindings[1].cbMaxLen = sizeof(SearchRow::name);
    bindings[1].wType = DBTYPE_WSTR;

    HACCESSOR hAccessor = DB_NULL_HACCESSOR;
    DBBINDSTATUS bindStatus[2]{};
    if (FAILED(accessor->CreateAccessor(DBACCESSOR_ROWDATA, 2, bindings.data(),
                                        sizeof(SearchRow), &hAccessor, bindStatus))) {
        return;
    }
    struct AccessorGuard {
        IAccessor* accessor = nullptr;
        HACCESSOR handle = DB_NULL_HACCESSOR;
        ~AccessorGuard() {
            if (accessor && handle != DB_NULL_HACCESSOR) accessor->ReleaseAccessor(handle, nullptr);
        }
    } accessorGuard{accessor.Get(), hAccessor};

    constexpr DBROWCOUNT kBatch = 32;
    while (results.size() < maxResults) {
        DBCOUNTITEM rowsObtained = 0;
        HROW* rawRows = nullptr;
        const HRESULT hr = rowset->GetNextRows(DB_NULL_HCHAPTER, 0, kBatch, &rowsObtained, &rawRows);
        struct RowsGuard {
            IRowset* rowset = nullptr;
            DBCOUNTITEM count = 0;
            HROW* rows = nullptr;
            ~RowsGuard() {
                if (rows) {
                    if (rowset && count > 0) rowset->ReleaseRows(count, rows, nullptr, nullptr, nullptr);
                    CoTaskMemFree(rows);
                }
            }
        } rowsGuard{rowset.Get(), rowsObtained, rawRows};

        if (FAILED(hr) || rowsObtained == 0) break;
        for (DBCOUNTITEM i = 0; i < rowsObtained && results.size() < maxResults; ++i) {
            SearchRow row{};
            if (FAILED(rowset->GetData(rawRows[i], hAccessor, &row))) continue;
            if (row.pathStatus != DBSTATUS_S_OK) continue;
            row.path[ARRAYSIZE(row.path) - 1] = L'\0';
            row.name[ARRAYSIZE(row.name) - 1] = L'\0';
            std::wstring path(row.path);
            if (HasBlockedExtension(path, {L".lnk", L".exe", L".dll", L".tmp"})) continue;
            if (!LocalPath(path, false, true)) continue;
            std::wstring key = NormalizeLower(path);
            if (!seen.insert(std::move(key)).second) continue;
            std::wstring displayName = (row.nameStatus == DBSTATUS_S_OK && row.name[0] != L'\0')
                                           ? std::wstring(row.name)
                                           : std::wstring(ExtractFileName(path));
            results.push_back({L"start:file-search:" + path, std::move(displayName), std::move(path)});
        }
        if (hr == DB_S_ENDOFROWSET) break;
    }
}

void ScanFallbackFolders(std::wstring_view trimmedQuery,
                         std::size_t maxResults,
                         std::unordered_set<std::wstring>& seen,
                         std::vector<StartFileResult>& results) {
    struct ScanDir {
        std::wstring path;
        int depth = 0;
    };
    struct Candidate {
        int score = 0;
        std::wstring name;
        std::wstring path;
    };

    std::queue<ScanDir> queue;
    std::unordered_set<std::wstring> seenDirs;
    const KNOWNFOLDERID folders[] = {
        FOLDERID_Desktop,
        FOLDERID_Documents,
        FOLDERID_Downloads,
        FOLDERID_Pictures,
    };
    for (const auto& folderId : folders) {
        std::wstring root = KnownPath(folderId);
        if (root.empty()) continue;
        if (root.size() > 3 && root.back() == L'\\') root.pop_back();
        if (!LocalPath(root, true)) continue;
        if (seenDirs.insert(NormalizeLower(root)).second) {
            queue.push({std::move(root), 0});
        }
    }

    std::vector<Candidate> candidates;
    std::size_t visited = 0;
    while (!queue.empty() && visited < kMaxScanEntries) {
        ScanDir current = std::move(queue.front());
        queue.pop();

        WIN32_FIND_DATAW data{};
        const std::wstring pattern = current.path + L"\\*";
        HANDLE rawFind = FindFirstFileW(pattern.c_str(), &data);
        if (rawFind == INVALID_HANDLE_VALUE) continue;
        struct FindGuard {
            HANDLE handle = INVALID_HANDLE_VALUE;
            ~FindGuard() {
                if (handle != INVALID_HANDLE_VALUE) FindClose(handle);
            }
        } findGuard{rawFind};

        do {
            if (std::wcscmp(data.cFileName, L".") == 0 || std::wcscmp(data.cFileName, L"..") == 0) {
                continue;
            }
            ++visited;
            if (visited > kMaxScanEntries) break;

            constexpr DWORD kSkipAttrs = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                                         FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
                                         FILE_ATTRIBUTE_DEVICE;
            if (data.dwFileAttributes & kSkipAttrs) continue;

            std::wstring fullPath = current.path;
            if (fullPath.back() != L'\\') fullPath.push_back(L'\\');
            fullPath.append(data.cFileName);
            if (fullPath.size() >= MAX_PATH) continue;

            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (current.depth < kMaxScanDepth && seenDirs.insert(NormalizeLower(fullPath)).second) {
                    queue.push({std::move(fullPath), current.depth + 1});
                }
                continue;
            }

            if (HasBlockedExtension(fullPath, {L".lnk", L".ini", L".tmp"})) continue;
            const int score = ScoreStartAppMatch(trimmedQuery, data.cFileName, L"", fullPath, L"");
            if (score > 0) {
                candidates.push_back({score, data.cFileName, std::move(fullPath)});
            }
        } while (FindNextFileW(rawFind, &data));
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.name.size() != b.name.size()) return a.name.size() < b.name.size();
        const int cmp = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
                                        a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0);
        if (cmp == CSTR_LESS_THAN || cmp == CSTR_GREATER_THAN) return cmp == CSTR_LESS_THAN;
        return a.path < b.path;
    });

    for (auto& candidate : candidates) {
        if (results.size() >= maxResults) break;
        if (!LocalPath(candidate.path, false, true)) continue;
        std::wstring key = NormalizeLower(candidate.path);
        if (!seen.insert(std::move(key)).second) continue;
        results.push_back({L"start:file-search:" + candidate.path,
                           std::move(candidate.name),
                           std::move(candidate.path)});
    }
}

void TrimBitmap(WidgetBitmap& image) {
    const auto width = image.width;
    const auto height = image.height;
    unsigned left = width;
    unsigned top = height;
    unsigned right = 0;
    unsigned bottom = 0;
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            if ((image.pixels[y * width + x] >> 24) <= 12u) continue;
            left = std::min(left, x);
            top = std::min(top, y);
            right = std::max(right, x + 1);
            bottom = std::max(bottom, y + 1);
        }
    }
    if (left >= right) return;
    const auto side = std::max(right - left, bottom - top);
    if (side * 100 >= std::max(width, height) * 92) return;
    WidgetBitmap result{side, side, {}};
    result.pixels.resize(static_cast<std::size_t>(side) * side);
    const int x0 = (static_cast<int>(left + right) - static_cast<int>(side)) / 2;
    const int y0 = (static_cast<int>(top + bottom) - static_cast<int>(side)) / 2;
    for (unsigned y = 0; y < side; ++y) {
        const auto sy = static_cast<unsigned>(y0 + static_cast<int>(y));
        if (sy >= height) continue;
        for (unsigned x = 0; x < side; ++x) {
            const auto sx = static_cast<unsigned>(x0 + static_cast<int>(x));
            if (sx < width) result.pixels[y * side + x] = image.pixels[sy * width + sx];
        }
    }
    image = std::move(result);
}

std::shared_ptr<const WidgetBitmap> BitmapPixels(IWICBitmapSource* source) {
    ComPtr<IWICBitmapSource> converted;
    UINT width = 0;
    UINT height = 0;
    if (!source || FAILED(source->GetSize(&width, &height)) || !width || !height ||
        width > 512 || height > 512 ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source, &converted)) || !converted) {
        return {};
    }
    auto image = std::make_shared<WidgetBitmap>();
    image->width = width;
    image->height = height;
    image->pixels.resize(static_cast<std::size_t>(width) * height);
    if (FAILED(converted->CopyPixels(nullptr, width * 4, width * height * 4,
                                     reinterpret_cast<BYTE*>(image->pixels.data())))) {
        return {};
    }
    bool visible = false;
    for (const auto pixel : image->pixels) {
        const auto alpha = pixel >> 24;
        if (((pixel >> 16) & 255u) > alpha ||
            ((pixel >> 8) & 255u) > alpha ||
            (pixel & 255u) > alpha) {
            return {};
        }
        if (alpha) visible = true;
    }
    if (!visible) return {};
    TrimBitmap(*image);
    return image;
}

}  // namespace

int ScoreStartAppMatch(std::wstring_view query, std::wstring_view name,
                       std::wstring_view group, std::wstring_view filePath,
                       std::wstring_view id) {
    const std::wstring_view trimmed = TrimView(query);
    if (trimmed.empty()) return 0;

    const auto tokens = SplitTokens(trimmed);
    if (tokens.empty()) return 0;

    struct WeightedField {
        std::wstring_view raw;
        std::wstring norm;
        double weight;
    };

    const std::wstring_view fileStem = filePath.empty() ? std::wstring_view{} : ExtractFileStem(filePath);
    const std::wstring_view idLeaf = id.empty() ? std::wstring_view{} : ExtractIdLeaf(id);

    const std::array<WeightedField, 4> fields{{
        {name, NormalizeLower(name), 1.0},
        {fileStem, NormalizeLower(fileStem), 0.9},
        {idLeaf, NormalizeLower(idLeaf), 0.75},
        {group, NormalizeLower(group), 0.6},
    }};

    int totalScore = 0;
    for (const auto tokenRaw : tokens) {
        const std::wstring tokenNorm = NormalizeLower(tokenRaw);
        if (tokenNorm.empty()) continue;

        int bestWeighted = 0;
        for (const auto& field : fields) {
            if (field.raw.empty() || field.norm.empty()) continue;
            const int fieldScore = ScoreTokenAgainstCandidate(tokenNorm, field.raw, field.norm);
            if (fieldScore <= 0) continue;
            const int weighted = static_cast<int>(static_cast<double>(fieldScore) * field.weight + 0.5);
            bestWeighted = std::max(bestWeighted, weighted);
        }
        if (bestWeighted == 0) return 0;
        totalScore += bestWeighted;
    }

    return totalScore;
}

std::vector<StartFileResult> SearchStartFiles(std::wstring_view query, std::size_t maxResults) {
    const std::wstring_view trimmed = TrimView(query);
    if (trimmed.empty() || maxResults == 0) return {};

    std::vector<StartFileResult> results;
    results.reserve(std::min<std::size_t>(maxResults, 64));
    std::unordered_set<std::wstring> seen;

    ComScope com(COINIT_MULTITHREADED);
    if (com.ok) {
        QuerySystemIndex(trimmed, maxResults, seen, results);
    }

    if (results.size() < maxResults) {
        ScanFallbackFolders(trimmed, maxResults, seen, results);
    }
    return results;
}

std::shared_ptr<const WidgetBitmap> ReadStartFileIcon(const std::wstring& path) {
    if (!LocalPath(path, false)) return {};

    ComScope com(COINIT_MULTITHREADED);
    if (!com.ok) return {};

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) || !factory) {
        return {};
    }

    ComPtr<IShellItem> item;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) && item) {
        ComPtr<IShellItemImageFactory> images;
        if (SUCCEEDED(item.As(&images)) && images) {
            struct BitmapGuard {
                HBITMAP value = nullptr;
                ~BitmapGuard() {
                    if (value) DeleteObject(value);
                }
            } bitmap;
            if (SUCCEEDED(images->GetImage({kIconSide, kIconSide}, SIIGBF_ICONONLY, &bitmap.value)) &&
                bitmap.value) {
                for (const auto alpha : {WICBitmapUsePremultipliedAlpha, WICBitmapUseAlpha}) {
                    ComPtr<IWICBitmap> source;
                    if (SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap.value, nullptr, alpha, &source))) {
                        if (auto image = BitmapPixels(source.Get())) return image;
                    }
                }
            }
        }
    }

    SHFILEINFOW info{};
    if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON) && info.hIcon) {
        struct IconGuard {
            HICON value = nullptr;
            ~IconGuard() {
                if (value) DestroyIcon(value);
            }
        } icon{info.hIcon};
        ComPtr<IWICBitmap> source;
        if (SUCCEEDED(factory->CreateBitmapFromHICON(icon.value, &source))) {
            return BitmapPixels(source.Get());
        }
    }
    return {};
}

bool OpenStartFile(const std::wstring& path) {
    if (!LocalPath(path, false)) return false;
    bool opened = false;
    try {
        std::thread worker([&] {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
            struct ComGuard {
                ~ComGuard() { CoUninitialize(); }
            } comGuard;
            opened = reinterpret_cast<INT_PTR>(
                ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
        });
        worker.join();
    } catch (const std::system_error&) {
        return false;
    }
    return opened;
}

bool OpenStartFileLocation(const std::wstring& path) {
    if (!LocalPath(path, false)) return false;
    bool opened = false;
    try {
        std::thread worker([&] {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
            struct ComGuard {
                ~ComGuard() { CoUninitialize(); }
            } comGuard;
            PIDLIST_ABSOLUTE rawPidl = nullptr;
            if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &rawPidl, 0, nullptr)) && rawPidl) {
                opened = SUCCEEDED(SHOpenFolderAndSelectItems(rawPidl, 0, nullptr, 0));
                CoTaskMemFree(rawPidl);
            }
        });
        worker.join();
    } catch (const std::system_error&) {
        return false;
    }
    return opened;
}

}  // namespace lume::platform::windows::control_center
