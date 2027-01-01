#pragma once
#include "core/dock/dock_model.h"
#include <array>
#include <string_view>

namespace lume::dock {

enum class AppGroup {
    Browser,
    Chat,
    Office,
    Creative,
    Media,
    Development,
    Games,
    Utilities,
    Files,
    Other
};

namespace detail {

inline constexpr unsigned char AsciiLower(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

inline constexpr bool IsAsciiWord(unsigned char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

inline constexpr bool IsPathSep(char c) noexcept {
    return c == '/' || c == '\\';
}

inline constexpr bool EqChar(char a, char b) noexcept {
    return AsciiLower(static_cast<unsigned char>(a)) ==
           AsciiLower(static_cast<unsigned char>(b));
}

inline constexpr bool EqPathChar(char a, char b) noexcept {
    return (IsPathSep(a) && IsPathSep(b)) || EqChar(a, b);
}

inline bool EqualsFold(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!EqChar(a[i], b[i])) return false;
    }
    return true;
}

inline bool ContainsFold(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= limit; ++i) {
        std::size_t j = 0;
        while (j < needle.size() && EqChar(haystack[i + j], needle[j])) ++j;
        if (j == needle.size()) return true;
    }
    return false;
}

inline bool HasWord(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= limit; ++i) {
        const bool leftOk = (i == 0) || !IsAsciiWord(static_cast<unsigned char>(haystack[i - 1]));
        const std::size_t end = i + needle.size();
        const bool rightOk = (end == haystack.size()) ||
                             !IsAsciiWord(static_cast<unsigned char>(haystack[end]));
        if (!leftOk || !rightOk) continue;
        std::size_t j = 0;
        while (j < needle.size() && EqChar(haystack[i + j], needle[j])) ++j;
        if (j == needle.size()) return true;
    }
    return false;
}

inline bool HasDirMarker(std::string_view dir, std::string_view marker) noexcept {
    if (dir.empty() || marker.empty() || dir.size() < marker.size()) return false;
    const std::size_t limit = dir.size() - marker.size();
    for (std::size_t i = 0; i <= limit; ++i) {
        const bool leftOk = (i == 0) || IsPathSep(dir[i - 1]);
        const std::size_t end = i + marker.size();
        const bool rightOk = (end == dir.size()) || IsPathSep(dir[end]);
        if (!leftOk || !rightOk) continue;
        std::size_t j = 0;
        while (j < marker.size() && EqPathChar(dir[i + j], marker[j])) ++j;
        if (j == marker.size()) return true;
    }
    return false;
}

struct SplitPath {
    std::string_view dir;
    std::string_view file;
    std::string_view stem;
    std::string_view ext;
};

inline std::string_view FileExtension(std::string_view file) noexcept {
    const std::size_t dot = file.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= file.size()) return {};
    return file.substr(dot);
}

inline SplitPath SplitEntryPath(std::string_view path) noexcept {
    SplitPath out{};
    const std::size_t sep = path.find_last_of("/\\");
    if (sep == std::string_view::npos) {
        out.file = path;
    } else {
        out.dir = path.substr(0, sep);
        out.file = path.substr(sep + 1);
    }
    out.ext = FileExtension(out.file);
    out.stem = out.ext.empty() ? out.file : out.file.substr(0, out.file.size() - out.ext.size());
    return out;
}

inline bool IsFileExtension(std::string_view ext) noexcept {
    static constexpr std::array<std::string_view, 62> kFileExts{
        ".pdf",  ".doc",  ".docx", ".xls",  ".xlsx", ".ppt",  ".pptx", ".wps",  ".et",   ".dps",
        ".txt",  ".md",   ".rtf",  ".csv",  ".tsv",  ".odt",  ".ods",  ".odp",  ".epub", ".mobi",
        ".azw3", ".ofd",  ".xmind",".json", ".xml",  ".yaml", ".yml",  ".log",  ".ini",  ".cfg",
        ".zip",  ".rar",  ".7z",   ".tar",  ".gz",   ".bz2",  ".xz",   ".iso",  ".png",  ".jpg",
        ".jpeg", ".webp", ".gif",  ".bmp",  ".svg",  ".tif",  ".tiff", ".heic", ".psd",  ".ai",
        ".mp4",  ".mkv",  ".avi",  ".mov",  ".mp3",  ".flac", ".wav",  ".m4a",  ".ogg",  ".wmv",
        ".flv",  ".webm",
    };
    for (const std::string_view candidate : kFileExts) {
        if (EqualsFold(ext, candidate)) return true;
    }
    return false;
}

inline bool HasAnyFileExt(std::string_view name) noexcept {
    const std::string_view ext = FileExtension(name);
    return !ext.empty() && IsFileExtension(ext);
}

template <std::size_t N>
inline bool AnyWord(std::string_view a, std::string_view b,
                    const std::array<std::string_view, N>& terms) noexcept {
    for (const std::string_view t : terms) {
        if (HasWord(a, t) || HasWord(b, t)) return true;
    }
    return false;
}

template <std::size_t N>
inline bool AnyExact(std::string_view a, std::string_view b,
                     const std::array<std::string_view, N>& terms) noexcept {
    for (const std::string_view t : terms) {
        if (EqualsFold(a, t) || EqualsFold(b, t)) return true;
    }
    return false;
}

template <std::size_t N>
inline bool AnySub(std::string_view a, std::string_view b,
                   const std::array<std::string_view, N>& terms) noexcept {
    for (const std::string_view t : terms) {
        if (ContainsFold(a, t) || ContainsFold(b, t)) return true;
    }
    return false;
}

struct DirRule {
    std::string_view marker;
    AppGroup group;
};

inline bool MatchDirRules(std::string_view dir, AppGroup& out) noexcept {
    static constexpr std::array<DirRule, 16> kDirRules{{
        {"microsoft\\edge", AppGroup::Browser},
        {"google\\chrome", AppGroup::Browser},
        {"mozilla firefox", AppGroup::Browser},
        {"microsoft vs code", AppGroup::Development},
        {"jetbrains", AppGroup::Development},
        {"steamapps", AppGroup::Games},
        {"steam", AppGroup::Games},
        {"epic games", AppGroup::Games},
        {"riot games", AppGroup::Games},
        {"wegame", AppGroup::Games},
        {"microsoft office", AppGroup::Office},
        {"kingsoft\\wps", AppGroup::Office},
        {"tencent\\wechat", AppGroup::Chat},
        {"tencent\\qq", AppGroup::Chat},
        {"tencent\\qqnt", AppGroup::Chat},
        {"adobe", AppGroup::Creative},
    }};
    for (const DirRule& rule : kDirRules) {
        if (HasDirMarker(dir, rule.marker)) {
            out = rule.group;
            return true;
        }
    }
    return false;
}

}  // namespace detail

inline AppGroup ClassifyLaunchpadEntry(const Entry& e) noexcept {
    using namespace detail;
    if (e.collection || e.kind != EntryKind::File) return AppGroup::Other;

    const SplitPath sp = SplitEntryPath(e.path);
    const bool isShortcut = EqualsFold(sp.ext, ".lnk");
    const bool isUrl = EqualsFold(sp.ext, ".url");
    const bool isExe = EqualsFold(sp.ext, ".exe");
    const std::string_view targetStem = (isShortcut || isUrl || isExe) ? sp.stem : sp.file;
    const std::string_view name = e.name;

    // Document, archive, image, and plain data files win over app keywords.
    if (IsFileExtension(sp.ext) || (isShortcut && HasAnyFileExt(sp.stem)) ||
        (!isExe && !isUrl && HasAnyFileExt(name))) {
        return AppGroup::Files;
    }

    // Check explicit cloud-drive/file-manager entries before browser tokens (e.g. Quark Drive vs Quark).
    static constexpr std::array<std::string_view, 9> kFilesSub{
        u8"网盘", u8"坚果云", u8"资源管理器", u8"文件管理", u8"云盘",
        "onedrive", "dropbox", "google drive", "file explorer",
    };
    if (AnySub(name, targetStem, kFilesSub) || EqualsFold(targetStem, "explorer")) {
        return AppGroup::Files;
    }

    // 1. Browser (checked before Chat so QQBrowser/Edge do not fall into Chat or Other).
    static constexpr std::array<std::string_view, 12> kBrowserWords{
        "chrome", "msedge", "ms edge", "microsoft edge", "edge browser", "edge beta",
        "edge dev", "edge canary", "firefox", "brave", "opera", "vivaldi",
    };
    static constexpr std::array<std::string_view, 5> kBrowserExact{
        "edge", "arc", "safari", "waterfox", "librewolf",
    };
    static constexpr std::array<std::string_view, 6> kBrowserSub{
        u8"浏览器", u8"火狐", u8"夸克", "qqbrowser", "ucbrowser", "tor browser",
    };
    if (AnyWord(name, targetStem, kBrowserWords) || AnyExact(name, targetStem, kBrowserExact) ||
        AnySub(name, targetStem, kBrowserSub)) {
        return AppGroup::Browser;
    }

    // 2. Media (checked before Chat so QQMusic/QQLive/QQ影音 classify as Media, and before Utilities for 迅雷影音).
    static constexpr std::array<std::string_view, 14> kMediaWords{
        "vlc", "potplayer", "mpv", "kmplayer", "mpc-hc", "mpc-be", "foobar2000",
        "musicbee", "aimp", "spotify", "itunes", "youtube", "netflix", "obs studio",
    };
    static constexpr std::array<std::string_view, 13> kMediaSub{
        u8"影音", u8"播放器", u8"音乐", u8"视频", u8"电影", u8"哔哩哔哩",
        u8"爱奇艺", u8"优酷", u8"斗鱼", u8"虎牙", "cloudmusic", "qqmusic", "qqlive",
    };
    static constexpr std::array<std::string_view, 5> kMediaMore{
        "apple music", "bilibili", "audacity", "kodi", "tencent video",
    };
    if (AnyWord(name, targetStem, kMediaWords) || AnyWord(name, targetStem, kMediaMore) ||
        AnySub(name, targetStem, kMediaSub) || EqualsFold(targetStem, "obs64")) {
        return AppGroup::Media;
    }

    // 3. Games (checked before Chat so QQ游戏/WeGame classify as Games).
    static constexpr std::array<std::string_view, 13> kGameWords{
        "steam", "steamvr", "epic games", "epicgameslauncher", "battle.net", "battlenet",
        "wegame", "ubisoft", "uplay", "gog galaxy", "xbox", "minecraft", "valorant",
    };
    static constexpr std::array<std::string_view, 7> kGameExact{
        "origin", "ea app", "dota", "dota2", "dota 2", "cs2", "csgo",
    };
    static constexpr std::array<std::string_view, 12> kGameSub{
        u8"游戏", u8"战网", u8"原神", u8"星穹铁道", u8"绝区零", u8"米哈游",
        u8"英雄联盟", u8"无畏契约", u8"我的世界", u8"模拟器", "genshin", "counter-strike",
    };
    if (AnyWord(name, targetStem, kGameWords) || AnyExact(name, targetStem, kGameExact) ||
        AnySub(name, targetStem, kGameSub)) {
        return AppGroup::Games;
    }

    // 4. Office (checked before Chat for QQ邮箱/腾讯文档/飞书文档, before Creative for Acrobat).
    static constexpr std::array<std::string_view, 15> kOfficeWords{
        "microsoft office", "office", "microsoft word", "winword", "excel", "powerpoint",
        "powerpnt", "outlook", "onenote", "libreoffice", "onlyoffice", "wps", "acrobat",
        "foxit", "foxmail",
    };
    static constexpr std::array<std::string_view, 6> kOfficeExact{
        "word", "notion", "obsidian", "typora", "logseq", "xmind",
    };
    static constexpr std::array<std::string_view, 11> kOfficeSub{
        u8"邮箱", u8"邮件", u8"文档", u8"表格", u8"演示", u8"笔记",
        u8"思维导图", u8"办公", u8"语雀", u8"印象笔记", u8"福昕",
    };
    static constexpr std::array<std::string_view, 4> kOfficeMore{
        "evernote", "thunderbird", "visio", "sumatrapdf",
    };
    if (AnyWord(name, targetStem, kOfficeWords) || AnyWord(name, targetStem, kOfficeMore) ||
        AnyExact(name, targetStem, kOfficeExact) || AnySub(name, targetStem, kOfficeSub)) {
        return AppGroup::Office;
    }

    // 5. Creative.
    static constexpr std::array<std::string_view, 13> kCreativeWords{
        "photoshop", "illustrator", "premiere", "after effects", "lightroom", "indesign",
        "blender", "davinci resolve", "capcut", "gimp", "inkscape", "krita", "figma",
    };
    static constexpr std::array<std::string_view, 7> kCreativeSub{
        u8"剪映", u8"必剪", u8"美图秀秀", u8"醒图", u8"剪辑", u8"建模", u8"绘画",
    };
    static constexpr std::array<std::string_view, 4> kCreativeMore{
        "canva", "autocad", "solidworks", "aseprite",
    };
    if (AnyWord(name, targetStem, kCreativeWords) || AnyWord(name, targetStem, kCreativeMore) ||
        AnySub(name, targetStem, kCreativeSub)) {
        return AppGroup::Creative;
    }

    // 6. Development (checked before Utilities so Notepad++ does not fall into Notepad).
    static constexpr std::array<std::string_view, 17> kDevWords{
        "orca", "antigravity", "codex", "vs code", "vscode", "visual studio code",
        "code - insiders", "code insiders", "claude code", "visual studio", "cursor",
        "windsurf", "pycharm", "webstorm", "intellij", "goland", "clion",
    };
    static constexpr std::array<std::string_view, 14> kDevMore{
        "rider", "phpstorm", "datagrip", "rustrover", "android studio", "sublime text",
        "notepad++", "neovim", "github", "gitlab", "docker", "postman", "apifox",
        "powershell",
    };
    static constexpr std::array<std::string_view, 10> kDevMore2{
        "windows terminal", "git bash", "git gui", "mobaxterm", "putty", "xshell",
        "wireshark", "dbeaver", "navicat", "godot",
    };
    static constexpr std::array<std::string_view, 9> kDevExact{
        "code", "git", "zed", "trae", "nvim", "vim", "pwsh", "wt", "cmd",
    };
    static constexpr std::array<std::string_view, 5> kDevSub{
        u8"开发者", u8"终端", u8"编译器", u8"命令提示符", "devenv",
    };
    if (AnyWord(name, targetStem, kDevWords) || AnyWord(name, targetStem, kDevMore) ||
        AnyWord(name, targetStem, kDevMore2) || AnyExact(name, targetStem, kDevExact) ||
        AnySub(name, targetStem, kDevSub) || EqualsFold(targetStem, "unity hub") ||
        EqualsFold(targetStem, "unreal engine")) {
        return AppGroup::Development;
    }

    // 7. Chat.
    static constexpr std::array<std::string_view, 13> kChatWords{
        "wechat", "weixin", "wxwork", "wecom", "qq", "qqnt", "tim", "telegram",
        "discord", "slack", "microsoft teams", "dingtalk", "feishu",
    };
    static constexpr std::array<std::string_view, 6> kChatMore{
        "lark", "zoom", "skype", "whatsapp", "signal", "kook",
    };
    static constexpr std::array<std::string_view, 2> kChatExact{"line", "yy"};
    static constexpr std::array<std::string_view, 7> kChatSub{
        u8"微信", u8"钉钉", u8"飞书", u8"腾讯会议", u8"yy语音", u8"开黑啦", u8"聊天",
    };
    if (AnyWord(name, targetStem, kChatWords) || AnyWord(name, targetStem, kChatMore) ||
        AnyExact(name, targetStem, kChatExact) || AnySub(name, targetStem, kChatSub)) {
        return AppGroup::Chat;
    }

    // 8. Utilities.
    static constexpr std::array<std::string_view, 16> kUtilWords{
        "7-zip", "winrar", "bandizip", "peazip", "powertoys", "snipaste", "sharex",
        "clash", "v2ray", "tailscale", "wireguard", "ccleaner", "wiztree", "treesize",
        "crystaldiskinfo", "hwinfo",
    };
    static constexpr std::array<std::string_view, 13> kUtilMore{
        "cpu-z", "gpu-z", "aida64", "autohotkey", "rufus", "ventoy", "keepass",
        "bitwarden", "1password", "notepad", "calculator", "task manager", "control panel",
    };
    static constexpr std::array<std::string_view, 7> kUtilMore2{
        "snipping tool", "qbittorrent", "motrix", "todesk", "anydesk", "teamviewer", "rustdesk",
    };
    static constexpr std::array<std::string_view, 7> kUtilExact{
        "7z", "7zfm", "everything", "calc", "taskmgr", "regedit", "settings",
    };
    static constexpr std::array<std::string_view, 13> kUtilSub{
        u8"记事本", u8"计算器", u8"任务管理器", u8"控制面板", u8"截图", u8"解压",
        u8"压缩", u8"清理", u8"迅雷", u8"火绒", u8"向日葵", u8"翻译", u8"加速器",
    };
    if (AnyWord(name, targetStem, kUtilWords) || AnyWord(name, targetStem, kUtilMore) ||
        AnyWord(name, targetStem, kUtilMore2) || AnyExact(name, targetStem, kUtilExact) ||
        AnySub(name, targetStem, kUtilSub)) {
        return AppGroup::Utilities;
    }

    // Fallback: explicit install directory markers when display name is generic.
    AppGroup byDir = AppGroup::Other;
    if (MatchDirRules(sp.dir, byDir)) return byDir;

    return AppGroup::Other;
}

}  // namespace lume::dock
