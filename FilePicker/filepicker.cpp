#include "../MyStyle/API/filepicker_api.h"
#include "../MyStyle/my_scrollbar_vscroll.h"
#include "../tooltip/tooltip.h"
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include <cwchar>
#include <cwctype>

namespace {

const wchar_t* kClassName = L"NSBFilePickerWindow";
const int IDC_ADDRESS = 2001;
const int IDC_UP = 2002;
const int IDC_NEW = 2003;
const int IDC_REFRESH = 2004;
const int IDC_FOLDER_LIST = 2005;
const int IDC_FILE_LIST = 2006;
const int IDC_FILE_NAME_LABEL = 2007;
const int IDC_FILE_NAME = 2008;
const int IDC_FILTER_LABEL = 2009;
const int IDC_OPEN = 2010;
const int IDC_CANCEL = 2011;

const COLORREF kBg = RGB(245, 246, 248);
const COLORREF kText = RGB(35, 35, 35);

struct ResolvedLabels {
    std::wstring title;
    std::wstring open;
    std::wstring cancel;
    std::wstring selectFolder;
    std::wstring up;
    std::wstring newFolder;
    std::wstring refresh;
    std::wstring fileName;
    std::wstring folderColumn;
    std::wstring fileColumn;
    std::wstring sizeColumn;
    std::wstring dateColumn;
    std::wstring filterLabel;
    std::wstring addressLabel;
};

struct PickerState {
    NSBFilePickerOptions* opt;
    HWND hwnd;
    HWND hAddress;
    HWND hFolderList;
    HWND hFileList;
    HWND hFileNameLabel;
    HWND hFileName;
    HWND hFilterLabel;
    HWND hUp;
    HWND hNew;
    HWND hRefresh;
    HWND hOpen;
    HWND hCancel;
    HFONT hFont;
    HFONT hBold;
    HBRUSH hBgBrush;
    ResolvedLabels lab;
    std::wstring currentDir;
    std::wstring initialDir;
    std::wstring filterSpec;
    std::wstring filterText;
    bool loading;
    bool done;
    bool accepted;
    HIMAGELIST hSystemImageList = nullptr;
    int iFolderClosed = -1;
    int iFolderOpen = -1;
    HMSB hFolderScroll = nullptr;
    HMSB hFileScroll = nullptr;
    int lastWidth = 0;
    int lastHeight = 0;
};

std::wstring Pick(const std::wstring& s, const wchar_t* fallback) {
    return s.empty() ? std::wstring(fallback) : s;
}

std::wstring GetText(HWND h) {
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return L"";
    std::wstring s(n, L'\0');
    GetWindowTextW(h, &s[0], n + 1);
    return s;
}

bool DirectoryExists(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring FullPath(const std::wstring& path) {
    if (path.empty()) return path;
    wchar_t buf[32768];
    DWORD n = GetFullPathNameW(path.c_str(), 32768, buf, nullptr);
    if (n > 0 && n < 32768) return std::wstring(buf, n);
    return path;
}

std::wstring ParentPath(const std::wstring& path) {
    std::wstring p = FullPath(path);
    while (p.size() > 1 && p.back() == L'\\') p.pop_back();
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return p;
    if (pos == 0) return L"\\";
    if (pos == 2 && p[1] == L':') return p.substr(0, 3);
    return p.substr(0, pos);
}

std::wstring NormalizeDir(const std::wstring& path) {
    std::wstring p = FullPath(path);
    if (DirectoryExists(p)) {
        while (p.size() > 3 && p.back() == L'\\') p.pop_back();
        return p;
    }
    return ParentPath(p);
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    if (dir.back() == L'\\' || dir.back() == L'/') return dir + name;
    return dir + L"\\" + name;
}

std::wstring FormatDate(const FILETIME& ft) {
    FILETIME lf;
    if (!FileTimeToLocalFileTime(&ft, &lf)) return L"";
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&lf, &st)) return L"";
    wchar_t buf[64];
    swprintf(buf, 64, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return buf;
}

bool WildcardMatch(const wchar_t* pat, const wchar_t* str) {
    if (!*pat) return !*str;
    if (*pat == L'*') return WildcardMatch(pat + 1, str) || (*str && WildcardMatch(pat, str + 1));
    if (*pat == L'?' || towlower(*pat) == towlower(*str)) return *str && WildcardMatch(pat + 1, str + 1);
    return false;
}

std::wstring ExtractFilterSpec(const wchar_t* filter) {
    std::wstring f = (filter && *filter) ? filter : L"*.*";
    size_t l = f.find(L'(');
    size_t r = f.find(L')', l == std::wstring::npos ? 0 : l);
    if (l != std::wstring::npos && r != std::wstring::npos && r > l) f = f.substr(l + 1, r - l - 1);
    if (f.empty()) f = L"*.*";
    return f;
}

bool FileMatches(const std::wstring& name, const std::wstring& specs) {
    if (specs.empty()) return true;
    size_t start = 0;
    while (start <= specs.size()) {
        size_t end = specs.find(L';', start);
        if (end == std::wstring::npos) end = specs.size();
        std::wstring pat = specs.substr(start, end - start);
        while (!pat.empty() && iswspace(pat.front())) pat.erase(pat.begin());
        while (!pat.empty() && iswspace(pat.back())) pat.pop_back();
        if (!pat.empty() && WildcardMatch(pat.c_str(), name.c_str())) return true;
        if (end == specs.size()) break;
        start = end + 1;
    }
    return false;
}

int AddItem(HWND lv, const std::wstring& name, const std::wstring& size,
            const std::wstring& date, int columnCount, int imageIndex) {
    LVITEMW it = {};
    it.mask = LVIF_TEXT | LVIF_IMAGE;
    it.iImage = imageIndex;
    it.iItem = ListView_GetItemCount(lv);
    it.pszText = const_cast<LPWSTR>(name.c_str());
    int idx = ListView_InsertItem(lv, &it);
    if (columnCount >= 2 && idx >= 0)
        ListView_SetItemText(lv, idx, 1, const_cast<LPWSTR>(size.c_str()));
    if (columnCount >= 3 && idx >= 0)
        ListView_SetItemText(lv, idx, 2, const_cast<LPWSTR>(date.c_str()));
    return idx;
}

std::wstring ListViewText(HWND lv, int item, int sub) {
    wchar_t buf[2048];
    buf[0] = 0;
    LVITEMW it = {};
    it.iSubItem = sub;
    it.pszText = buf;
    it.cchTextMax = 2048;
    SendMessageW(lv, LVM_GETITEMTEXTW, (WPARAM)item, (LPARAM)&it);
    return buf;
}

void ResolveLabels(PickerState* st) {
    NSBFilePickerLabels& l = st->opt->labels;
    bool folder = st->opt->selectFolder != FALSE;
    st->lab.title = Pick(l.title, folder ? L"Select Folder" : L"Open");
    st->lab.open = Pick(l.open, L"Open");
    st->lab.cancel = Pick(l.cancel, L"Cancel");
    st->lab.selectFolder = Pick(l.selectFolder, L"Select Folder");
    st->lab.up = Pick(l.up, L"Up");
    st->lab.newFolder = Pick(l.newFolder, L"New Folder");
    st->lab.refresh = Pick(l.refresh, L"Refresh");
    st->lab.fileName = Pick(l.fileName, L"File name:");
    st->lab.folderColumn = Pick(l.folderColumn, L"Folders");
    st->lab.fileColumn = Pick(l.fileColumn, L"Name");
    st->lab.sizeColumn = Pick(l.sizeColumn, L"Size");
    st->lab.sizeColumn = Pick(l.sizeColumn, L"Size");
    st->lab.dateColumn = Pick(l.dateColumn, L"Modified");
    st->lab.filterLabel = Pick(l.filterLabel, L"File type:");
    st->lab.addressLabel = Pick(l.addressLabel, L"Address:");
}

void Finish(PickerState* st, bool accepted);

LRESULT CALLBACK AddressSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    PickerState* st = (PickerState*)ref;
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        std::wstring p = GetText(hwnd);
        if (!st->currentDir.empty()) {
            std::wstring normalized = NormalizeDir(p);
            if (DirectoryExists(normalized)) {
                SendMessageW(st->hwnd, WM_APP + 10, 0, (LPARAM)normalized.c_str());
            } else {
                SetWindowTextW(hwnd, st->currentDir.c_str());
            }
        }
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK FileNameSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    PickerState* st = (PickerState*)ref;
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        Finish(st, true);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

bool LoadDirectory(PickerState* st, const std::wstring& raw) {
    std::wstring dir = NormalizeDir(raw);
    if (!DirectoryExists(dir)) return false;
    st->currentDir = dir;
    SetWindowTextW(st->hAddress, dir.c_str());
    st->loading = true;
    ListView_DeleteAllItems(st->hFolderList);
    ListView_DeleteAllItems(st->hFileList);

    struct Entry { std::wstring name; std::wstring date; std::wstring size; };
    std::vector<Entry> folders;
    std::vector<Entry> files;

    std::wstring pattern = JoinPath(dir, L"*");
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            std::wstring date = FormatDate(fd.ftLastWriteTime);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                folders.push_back({ name, date, L"" });
            } else if (!st->opt->selectFolder && FileMatches(name, st->filterSpec)) {
                ULONGLONG size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                std::wstring sizeText;
                if (size < 1024)
                    sizeText = std::to_wstring(size) + L" B";
                else if (size < 1024ULL * 1024ULL)
                    sizeText = std::to_wstring(size / 1024) + L" KB";
                else if (size < 1024ULL * 1024ULL * 1024ULL)
                    sizeText = std::to_wstring(size / (1024ULL * 1024ULL)) + L" MB";
                else
                    sizeText = std::to_wstring(size / (1024ULL * 1024ULL * 1024ULL)) + L" GB";
                files.push_back({ name, date, sizeText });
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    auto cmp = [](const Entry& a, const Entry& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    };
    std::sort(folders.begin(), folders.end(), cmp);
    std::sort(files.begin(), files.end(), cmp);

    std::wstring parent = ParentPath(dir);
    if (!parent.empty() && _wcsicmp(parent.c_str(), dir.c_str()) != 0)
        AddItem(st->hFolderList, L"..", L"", L"", 1, st->iFolderClosed);
    for (const Entry& e : folders)
        AddItem(st->hFolderList, e.name, L"", L"", 1, st->iFolderClosed);
    for (const Entry& e : files) {
        std::wstring full = JoinPath(dir, e.name);
        SHFILEINFOW sfi = {};
        SHGetFileInfoW(full.c_str(), 0, &sfi, sizeof(sfi),
                       SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
        AddItem(st->hFileList, e.name, e.size, e.date, 3, sfi.iIcon);
    }
    if (st->hFolderScroll) msb_sync(st->hFolderScroll);
    if (st->hFileScroll) msb_sync(st->hFileScroll);

    st->loading = false;
    InvalidateRect(st->hwnd, nullptr, TRUE);
    return true;
}

LRESULT CALLBACK PickerButtonSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                      UINT_PTR id, DWORD_PTR);


void CreateControls(PickerState* st) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HDC dc = GetDC(nullptr);
    UINT dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    if (!dpi) dpi = 96;
    int point12 = -MulDiv(12, dpi, 72);
    st->hFont = CreateFontW(point12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    st->hBold = CreateFontW(point12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    st->hBgBrush = CreateSolidBrush(kBg);

    st->hUp = CreateWindowExW(0, L"BUTTON", st->lab.up.c_str(), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_UP, inst, nullptr);
    st->hNew = CreateWindowExW(0, L"BUTTON", st->lab.newFolder.c_str(), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_NEW, inst, nullptr);
    st->hRefresh = CreateWindowExW(0, L"BUTTON", st->lab.refresh.c_str(), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_REFRESH, inst, nullptr);
    st->hAddress = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_ADDRESS, inst, nullptr);

    st->hFolderList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_FOLDER_LIST, inst, nullptr);
    ListView_SetExtendedListViewStyle(st->hFolderList,
        LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SendMessageW(st->hFolderList, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SHFILEINFOW sfiList = {};
    st->hSystemImageList = (HIMAGELIST)SHGetFileInfoW(L"C:\\",
        FILE_ATTRIBUTE_DIRECTORY, &sfiList, sizeof(sfiList),
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
    ZeroMemory(&sfiList, sizeof(sfiList));
    SHGetFileInfoW(L"x", FILE_ATTRIBUTE_DIRECTORY, &sfiList, sizeof(sfiList),
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
    st->iFolderClosed = sfiList.iIcon;
    ZeroMemory(&sfiList, sizeof(sfiList));
    SHGetFileInfoW(L"x", FILE_ATTRIBUTE_DIRECTORY, &sfiList, sizeof(sfiList),
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES | SHGFI_OPENICON);
    st->iFolderOpen = sfiList.iIcon;
    LVCOLUMNW col = {};
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = const_cast<LPWSTR>(st->lab.folderColumn.c_str());
    col.cx = 200;
    ListView_InsertColumn(st->hFolderList, 0, &col);

    st->hFileList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_FILE_LIST, inst, nullptr);
    ListView_SetExtendedListViewStyle(st->hFileList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    col.pszText = const_cast<LPWSTR>(st->lab.fileColumn.c_str());
    col.cx = 260;
    ListView_InsertColumn(st->hFileList, 0, &col);
    col.pszText = const_cast<LPWSTR>(st->lab.sizeColumn.c_str());
    col.cx = 90;
    ListView_InsertColumn(st->hFileList, 1, &col);
    col.pszText = const_cast<LPWSTR>(st->lab.dateColumn.c_str());
    col.cx = 140;
    ListView_InsertColumn(st->hFileList, 2, &col);

    if (st->hSystemImageList) {
        ListView_SetImageList(st->hFolderList, st->hSystemImageList, LVSIL_SMALL);
        ListView_SetImageList(st->hFileList, st->hSystemImageList, LVSIL_SMALL);
    }
    st->hFolderScroll = msb_attach(st->hFolderList, MSB_VERTICAL | MSB_NOHIDE);
    st->hFileScroll = msb_attach(st->hFileList, MSB_VERTICAL | MSB_NOHIDE);

    st->hFileNameLabel = CreateWindowExW(0, L"STATIC", st->lab.fileName.c_str(),
        WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_FILE_NAME_LABEL, inst, nullptr);
    st->hFileName = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_FILE_NAME, inst, nullptr);
    st->hFilterLabel = CreateWindowExW(0, L"STATIC", st->filterText.c_str(),
        WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_FILTER_LABEL, inst, nullptr);

    const wchar_t* openText = st->opt->selectFolder ? st->lab.selectFolder.c_str() : st->lab.open.c_str();
    st->hOpen = CreateWindowExW(0, L"BUTTON", openText, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_OPEN, inst, nullptr);
    st->hCancel = CreateWindowExW(0, L"BUTTON", st->lab.cancel.c_str(), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_CANCEL, inst, nullptr);

    auto addIconButtonTip = [&](HWND button, int shellIconIndex,
                                const std::wstring& text) {
        if (!button) return;
        SetWindowTextW(button, L"");
        HICON icon = nullptr;
        if (PrivateExtractIconsW(L"shell32.dll", shellIconIndex,
                                 36, 36, &icon, nullptr, 1, 0) <= 0 || !icon) {
            icon = nullptr;
        }
        if (icon) SetPropW(button, L"PickerShellIcon", icon);
        std::wstring* tipText = new std::wstring(text);
        SetPropW(button, L"PickerCustomTipText", (HANDLE)tipText);
    };
    addIconButtonTip(st->hUp, 146, st->lab.up);
    addIconButtonTip(st->hNew, 296, st->lab.newFolder);
    addIconButtonTip(st->hRefresh, 238, st->lab.refresh);

    HWND controls[] = { st->hAddress, st->hFolderList, st->hFileList, st->hFileName, st->hFileNameLabel, st->hFilterLabel };
    for (HWND c : controls) SendMessageW(c, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hOpen, WM_SETFONT, (WPARAM)st->hBold, TRUE);
    SendMessageW(st->hCancel, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hUp, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hNew, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hRefresh, WM_SETFONT, (WPARAM)st->hFont, TRUE);

    for (HWND button : { st->hUp, st->hNew, st->hRefresh, st->hOpen, st->hCancel })
        if (button) SetWindowSubclass(button, PickerButtonSubclass, 1, (DWORD_PTR)st);

    SetWindowSubclass(st->hAddress, AddressSubclassProc, 1, (DWORD_PTR)st);
    SetWindowSubclass(st->hFileName, FileNameSubclassProc, 2, (DWORD_PTR)st);
}

void DrawOwnerButton(LPDRAWITEMSTRUCT dis, PickerState* st) {
    RECT rc = dis->rcItem;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool hot = GetPropW(dis->hwndItem, L"PickerButtonHot") != nullptr;
    COLORREF base;
    switch (dis->CtlID) {
        case IDC_OPEN: base = pressed ? RGB(100, 160, 100) : hot ? RGB(155, 205, 155) : RGB(175, 215, 175); break;
        case IDC_CANCEL: base = pressed ? RGB(190, 100, 100) : hot ? RGB(225, 145, 145) : RGB(235, 175, 175); break;
        default: base = pressed ? RGB(90, 155, 215) : hot ? RGB(130, 185, 230) : RGB(160, 205, 240); break;
    }
    HBRUSH br = CreateSolidBrush(base);
    FillRect(dis->hDC, &rc, br);
    DeleteObject(br);

    HPEN pen = CreatePen(PS_SOLID, 1, RGB(120, 124, 130));
    HPEN oldPen = (HPEN)SelectObject(dis->hDC, pen);
    HBRUSH oldBr = (HBRUSH)SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
    Rectangle(dis->hDC, rc.left, rc.top, rc.right, rc.bottom);
    SelectObject(dis->hDC, oldBr);
    SelectObject(dis->hDC, oldPen);
    DeleteObject(pen);

    wchar_t text[512];
    GetWindowTextW(dis->hwndItem, text, 512);
    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, kText);

    if (dis->CtlID == IDC_UP || dis->CtlID == IDC_NEW || dis->CtlID == IDC_REFRESH) {
        HICON icon = (HICON)GetPropW(dis->hwndItem, L"PickerShellIcon");
        if (icon) {
            int size = 36;
            int x = rc.left + (rc.right - rc.left - size) / 2;
            int y = rc.top + (rc.bottom - rc.top - size) / 2;
            DrawIconEx(dis->hDC, x, y, icon, size, size, 0, nullptr, DI_NORMAL);
        }
        return;
    }
    HFONT oldFont = (HFONT)SelectObject(dis->hDC, st ? st->hFont : GetStockObject(DEFAULT_GUI_FONT));
    RECT tr = rc;
    if (dis->itemState & ODS_SELECTED) OffsetRect(&tr, 1, 1);
    DrawTextW(dis->hDC, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dis->hDC, oldFont);
}

LRESULT CALLBACK PickerButtonSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                      UINT_PTR id, DWORD_PTR ref) {
    PickerState* st = (PickerState*)ref;
    switch (msg) {
        case WM_MOUSEMOVE:
            if (!GetPropW(hwnd, L"PickerButtonHot")) {
                SetPropW(hwnd, L"PickerButtonHot", (HANDLE)1);
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (st) {
                std::wstring* tipText = (std::wstring*)GetPropW(hwnd, L"PickerCustomTipText");
                if (tipText) {
                    POINT pt = {};
                    GetCursorPos(&pt);
                    RECT rc = {};
                    GetWindowRect(hwnd, &rc);
                    std::vector<TooltipEntry> entries = { { L"", *tipText } };
                    ShowMultilingualTooltip(entries, pt.x, pt.y, st->hwnd, rc.top);
                }
            }
            break;
        case WM_MOUSELEAVE:
            RemovePropW(hwnd, L"PickerButtonHot");
            HideTooltip();
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case WM_NCDESTROY:
            RemovePropW(hwnd, L"PickerButtonHot");
            if (std::wstring* tipText =
                    (std::wstring*)GetPropW(hwnd, L"PickerCustomTipText")) {
                delete tipText;
                RemovePropW(hwnd, L"PickerCustomTipText");
            }
            RemoveWindowSubclass(hwnd, PickerButtonSubclass, id);
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

int MeasureOwnerButton(PickerState* st, const std::wstring& text) {
    HDC dc = GetDC(st->hwnd);
    HFONT old = (HFONT)SelectObject(dc, st->hFont);
    SIZE sz = {};
    GetTextExtentPoint32W(dc, text.c_str(), (int)text.size(), &sz);
    SelectObject(dc, old);
    ReleaseDC(st->hwnd, dc);
    int width = sz.cx + 32;
    return width < 90 ? 90 : width;
}

void LayoutPicker(PickerState* st) {
    RECT rc;
    GetClientRect(st->hwnd, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;
    int margin = 8;
    int gap = 6;
    int btnH = 36;
    int toolbarH = btnH + 16;
    int bottomH = 112;
    int x = margin;
    int upW = 44;
    int newW = 44;
    int refreshW = 44;
    int totalToolbarW = upW + newW + refreshW + gap * 2;
    int addrY = 8;
    int addrH = 30;
    if (totalToolbarW + 280 <= W) {
        MoveWindow(st->hUp, x, 8, upW, btnH, TRUE); x += upW + gap;
        MoveWindow(st->hNew, x, 8, newW, btnH, TRUE); x += newW + gap;
        MoveWindow(st->hRefresh, x, 8, refreshW, btnH, TRUE); x += refreshW + gap;
        int addrW = W - x - margin;
        if (addrW < 180) addrW = 180;
        MoveWindow(st->hAddress, x, addrY, addrW, addrH, TRUE);
        toolbarH = btnH + 16;
    } else {
        MoveWindow(st->hUp, margin, 8, upW, btnH, TRUE);
        MoveWindow(st->hNew, margin + upW + gap, 8, newW, btnH, TRUE);
        MoveWindow(st->hRefresh, margin + upW + newW + gap * 2, 8, refreshW, btnH, TRUE);
        MoveWindow(st->hAddress, margin, 8 + btnH + gap, W - 2 * margin, addrH, TRUE);
        toolbarH = 2 * btnH + 18;
    }

    int midTop = toolbarH + margin;
    int bottomTop = H - bottomH - margin;
    int midH = bottomTop - midTop;
    if (midH < 80) midH = 80;
    int leftW = W * 25 / 100;
    if (leftW < 180) leftW = 180;
    if (leftW > W - 300) leftW = W - 300;
    if (leftW < 120) leftW = 120;
    MoveWindow(st->hFolderList, margin, midTop, leftW, midH, TRUE);
    int rightX = margin + leftW + 8;
    int rightW = W - rightX - margin;
    if (rightW < 100) rightW = 100;
    MoveWindow(st->hFileList, rightX, midTop, rightW, midH, TRUE);

    int by = H - bottomH + 12;
    if (st->opt->selectFolder) {
        ShowWindow(st->hFileNameLabel, SW_HIDE);
        ShowWindow(st->hFileName, SW_HIDE);
        ShowWindow(st->hFilterLabel, SW_HIDE);
    } else {
        ShowWindow(st->hFileNameLabel, SW_SHOW);
        ShowWindow(st->hFileName, SW_SHOW);
        ShowWindow(st->hFilterLabel, SW_SHOW);
        HDC dc = GetDC(st->hwnd);
        HFONT old = (HFONT)SelectObject(dc, st->hFont);
        SIZE nameLabelSz = {};
        GetTextExtentPoint32W(dc, st->lab.fileName.c_str(),
                              (int)st->lab.fileName.size(), &nameLabelSz);
        SelectObject(dc, old);
        ReleaseDC(st->hwnd, dc);

        int nameLabelW = nameLabelSz.cx + 12;
        int nameEditW = W - 2 * margin - nameLabelW - 12;
        if (nameEditW < 220) nameEditW = 220;
        MoveWindow(st->hFileNameLabel, margin, by, nameLabelW, 34, TRUE);
        MoveWindow(st->hFileName, margin + nameLabelW + gap, by,
                   nameEditW, 34, TRUE);
        MoveWindow(st->hFilterLabel,
                   margin, by + 40, W - 2 * margin, 34, TRUE);
    }

    int openW = MeasureOwnerButton(st, st->opt->selectFolder
        ? st->lab.selectFolder : st->lab.open);
    int cancelW = MeasureOwnerButton(st, st->lab.cancel);
    int actionY = bottomH > 86 ? H - 42 : by - 2;
    int cancelX = W - margin - cancelW;
    int openX = cancelX - gap - openW;
    MoveWindow(st->hOpen, openX, actionY, openW, btnH, TRUE);
    MoveWindow(st->hCancel, cancelX, actionY, cancelW, btnH, TRUE);

    ListView_SetColumnWidth(st->hFolderList, 0, leftW - 24);
    if (!st->opt->selectFolder) {
        int sizeW = 90;
        int dateW = 150;
        int nameW = rightW - sizeW - dateW - 30;
        if (nameW < 180) nameW = 180;
        ListView_SetColumnWidth(st->hFileList, 0, nameW);
        ListView_SetColumnWidth(st->hFileList, 1, sizeW);
        ListView_SetColumnWidth(st->hFileList, 2, dateW);
    }
}

void Finish(PickerState* st, bool accepted) {
    if (!st || st->done) return;
    st->done = true;
    st->accepted = accepted;
    if (st->hwnd) DestroyWindow(st->hwnd);
}

void Accept(PickerState* st) {
    if (st->opt->selectFolder) {
        Finish(st, true);
        return;
    }
    std::wstring name = GetText(st->hFileName);
    if (name.empty()) {
        int sel = ListView_GetNextItem(st->hFileList, -1, LVNI_SELECTED);
        if (sel >= 0) name = ListViewText(st->hFileList, sel, 0);
    }
    if (name.empty()) return;
    SetWindowTextW(st->hFileName, name.c_str());
    Finish(st, true);
}

void CreateNewFolder(PickerState* st) {
    if (st->currentDir.empty()) return;
    int n = 1;
    std::wstring name = L"New folder";
    std::wstring path = JoinPath(st->currentDir, name);
    while (DirectoryExists(path)) {
        ++n;
        name = L"New folder (" + std::to_wstring(n) + L")";
        path = JoinPath(st->currentDir, name);
    }
    CreateDirectoryW(path.c_str(), nullptr);
    LoadDirectory(st, st->currentDir);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PickerState* st = (PickerState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        st = (PickerState*)((CREATESTRUCTW*)lp)->lpCreateParams;
        st->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        CreateControls(st);
        SetWindowTextW(hwnd, st->lab.title.c_str());
        LoadDirectory(st, st->initialDir);
        LayoutPicker(st);
        return 0;
    }
    case WM_SIZE:
        if (st) {
            LayoutPicker(st);
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            HDC dc = GetDC(hwnd);
            UINT dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSX) : 96;
            if (dc) ReleaseDC(hwnd, dc);
            if (!dpi) dpi = 96;
            st->lastWidth = MulDiv(rc.right - rc.left, 96, dpi);
            st->lastHeight = MulDiv(rc.bottom - rc.top, 96, dpi);
        }
        return 0;
    case WM_ERASEBKGND:
        if (st && st->hBgBrush) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect((HDC)wp, &rc, st->hBgBrush);
            return 1;
        }
        break;
    case WM_CTLCOLORSTATIC:
        if (st && st->hBgBrush) {
            SetBkColor((HDC)wp, kBg);
            SetTextColor((HDC)wp, kText);
            return (LRESULT)st->hBgBrush;
        }
        break;
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wp, RGB(255, 255, 255));
        SetTextColor((HDC)wp, kText);
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    case WM_DRAWITEM:
        if (st && ((LPDRAWITEMSTRUCT)lp)->CtlType == ODT_BUTTON) {
            DrawOwnerButton((LPDRAWITEMSTRUCT)lp, st);
            return TRUE;
        }
        break;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (code == BN_CLICKED) {
            if (id == IDC_UP) {
                if (st) LoadDirectory(st, ParentPath(st->currentDir));
                return 0;
            }
            if (id == IDC_NEW) {
                if (st) CreateNewFolder(st);
                return 0;
            }
            if (id == IDC_REFRESH) {
                if (st) LoadDirectory(st, st->currentDir);
                return 0;
            }
            if (id == IDC_OPEN) {
                if (st) Accept(st);
                return 0;
            }
            if (id == IDC_CANCEL) {
                if (st) Finish(st, false);
                return 0;
            }
        }
        break;
    }
    case WM_NOTIFY: {
        if (!st) break;
        NMHDR* nh = (NMHDR*)lp;
        if (nh->hwndFrom == st->hFolderList && nh->code == LVN_ITEMCHANGED) {
            if (st->loading) return 0;
            NMLISTVIEW* nv = (NMLISTVIEW*)lp;
            if (!(nv->uChanged & LVIF_STATE)) return 0;
            int count = ListView_GetItemCount(st->hFolderList);
            for (int i = 0; i < count; ++i) {
                LVITEMW lvi = {};
                lvi.mask = LVIF_IMAGE;
                lvi.iItem = i;
                lvi.iSubItem = 0;
                lvi.iImage = (i == nv->iItem &&
                              (nv->uNewState & LVIS_SELECTED))
                    ? st->iFolderOpen
                    : st->iFolderClosed;
                ListView_SetItem(st->hFolderList, &lvi);
            }
            return 0;
        }
        if (nh->hwndFrom == st->hFolderList && nh->code == NM_DBLCLK) {
            int sel = ListView_GetNextItem(st->hFolderList, -1, LVNI_SELECTED);
            if (sel >= 0) {
                std::wstring name = ListViewText(st->hFolderList, sel, 0);
                if (name == L"..")
                    LoadDirectory(st, ParentPath(st->currentDir));
                else
                    LoadDirectory(st, JoinPath(st->currentDir, name));
            }
            return 0;
        }
        if (nh->hwndFrom == st->hFileList && nh->code == NM_DBLCLK) {
            int sel = ListView_GetNextItem(st->hFileList, -1, LVNI_SELECTED);
            if (sel >= 0) {
                std::wstring name = ListViewText(st->hFileList, sel, 0);
                SetWindowTextW(st->hFileName, name.c_str());
                Accept(st);
            }
            return 0;
        }
        if (nh->hwndFrom == st->hFileList && nh->code == LVN_ITEMCHANGED) {
            if (st->loading) return 0;
            NMLISTVIEW* nv = (NMLISTVIEW*)lp;
            if ((nv->uChanged & LVIF_STATE) && (nv->uNewState & LVIS_SELECTED)) {
                std::wstring name = ListViewText(st->hFileList, nv->iItem, 0);
                SetWindowTextW(st->hFileName, name.c_str());
            }
            return 0;
        }
        break;
    }
    case WM_APP + 10: {
        if (st) {
            const wchar_t* p = (const wchar_t*)lp;
            if (p) LoadDirectory(st, p);
        }
        return 0;
    }
    case WM_CLOSE:
        if (st) Finish(st, false);
        return 0;
    case WM_DESTROY:
        if (st) {
            if (st->hFolderScroll) msb_detach(st->hFolderScroll);
            if (st->hFileScroll) msb_detach(st->hFileScroll);
        }
        for (HWND button : { st ? st->hUp : nullptr,
                             st ? st->hNew : nullptr,
                             st ? st->hRefresh : nullptr }) {
            if (!button) continue;
            HICON icon = (HICON)GetPropW(button, L"PickerShellIcon");
            if (icon) DestroyIcon(icon);
            RemovePropW(button, L"PickerShellIcon");
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

void NSBFilePickerFillEnglishLabels(NSBFilePickerLabels* labels) {
    if (!labels) return;
    labels->title = L"Open";
    labels->open = L"Open";
    labels->cancel = L"Cancel";
    labels->selectFolder = L"Select Folder";
    labels->up = L"Up";
    labels->newFolder = L"New Folder";
    labels->refresh = L"Refresh";
    labels->fileName = L"File name:";
    labels->folderColumn = L"Folders";
    labels->fileColumn = L"Name";
    labels->sizeColumn = L"Size";
    labels->dateColumn = L"Modified";
    labels->filterLabel = L"File type:";
    labels->addressLabel = L"Address:";
}

BOOL NSBFilePickerOpen(NSBFilePickerOptions* opt) {
    if (!opt) return FALSE;

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClassName;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    PickerState st = {};
    st.opt = opt;
    ResolveLabels(&st);
    st.filterSpec = ExtractFilterSpec(opt->filter);
    st.filterText = st.lab.filterLabel;
    if (opt->filter && *opt->filter) {
        st.filterText += L" ";
        st.filterText += opt->filter;
    }

    std::wstring start;
    if (opt->initialFolder && *opt->initialFolder) start = opt->initialFolder;
    else if (opt->lastFolder && *opt->lastFolder) start = opt->lastFolder;
    if (!DirectoryExists(start)) {
        wchar_t cwd[32768];
        DWORD n = GetCurrentDirectoryW(32768, cwd);
        if (n > 0 && n < 32768) start = cwd;
    }
    st.initialDir = NormalizeDir(start);

    st.done = false;
    st.accepted = false;
    st.loading = false;

    HWND owner = opt->owner;
    if (owner) EnableWindow(owner, FALSE);

    HDC dc = GetDC(nullptr);
    UINT dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    if (!dpi) dpi = 96;
    int W = opt->lastWidth > 0
        ? MulDiv(opt->lastWidth, dpi, 96)
        : MulDiv(810, dpi, 96);
    int H = opt->lastHeight > 0
        ? MulDiv(opt->lastHeight, dpi, 96)
        : MulDiv(407, dpi, 96);
    RECT pr = {};
    HMONITOR monitor = owner
        ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(POINT{ GetSystemMetrics(SM_CXSCREEN) / 2,
                                  GetSystemMetrics(SM_CYSCREEN) / 2 },
                           MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(monitor, &mi)) {
        int workW = mi.rcWork.right - mi.rcWork.left;
        int workH = mi.rcWork.bottom - mi.rcWork.top;
        if (W > workW) W = workW;
        if (H > workH) H = workH;
    }
    if (owner) GetWindowRect(owner, &pr);
    int x = owner
        ? pr.left + ((pr.right - pr.left) - W) / 2
        : (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int y = owner
        ? pr.top + ((pr.bottom - pr.top) - H) / 2
        : (GetSystemMetrics(SM_CYSCREEN) - H) / 2;
    if (GetMonitorInfoW(monitor, &mi)) {
        if (x < mi.rcWork.left) x = mi.rcWork.left;
        if (y < mi.rcWork.top) y = mi.rcWork.top;
        if (x + W > mi.rcWork.right) x = mi.rcWork.right - W;
        if (y + H > mi.rcWork.bottom) y = mi.rcWork.bottom - H;
    }

    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, st.lab.title.c_str(),
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        x, y, W, H, owner, nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd) {
        if (owner) EnableWindow(owner, TRUE);
        return FALSE;
    }

    MSG msg;
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }

    BOOL ok = FALSE;
    if (st.accepted) {
        std::wstring result;
        if (opt->selectFolder) {
            result = st.currentDir;
        } else {
            std::wstring name = GetText(st.hFileName);
            if (!name.empty()) result = JoinPath(st.currentDir, name);
        }
        if (!result.empty() && opt->selectedPath && opt->selectedPathCch > 0) {
            wcsncpy(opt->selectedPath, result.c_str(), opt->selectedPathCch - 1);
            opt->selectedPath[opt->selectedPathCch - 1] = 0;
            ok = TRUE;
        }
    }
    if (opt->lastFolderOut && opt->lastFolderOutCch > 0) {
        wcsncpy(opt->lastFolderOut, st.currentDir.c_str(), opt->lastFolderOutCch - 1);
        opt->lastFolderOut[opt->lastFolderOutCch - 1] = 0;
    }
    if (opt->lastWidthOut && st.lastWidth > 0)
        *opt->lastWidthOut = st.lastWidth;
    if (opt->lastHeightOut && st.lastHeight > 0)
        *opt->lastHeightOut = st.lastHeight;
    return ok;
}
