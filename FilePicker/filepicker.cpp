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
#include <gdiplus.h>
#include "../nanosvg.h"
#include "../nanosvgrast.h"
#include <cmath>
#include <cwchar>
#include <cwctype>

namespace {

const wchar_t* kClassName = L"NSBFilePickerWindow";
const int IDC_ADDRESS = 2001;
const int IDC_UP = 2002;
const int IDC_NEW = 2003;
const int IDC_REFRESH = 2004;
const int IDC_HOME = 2015;
const int IDC_FOLDER_LIST = 2005;
const int IDC_FILE_LIST = 2006;
const int IDC_FILE_NAME_LABEL = 2007;
const int IDC_FILE_NAME = 2008;
const int IDC_FILTER_LABEL = 2009;
const int IDC_OPEN = 2010;
const int IDC_CANCEL = 2011;
const int IDC_FILTER = 2012;
const int IDC_PREVIEW = 2013;
const int IDC_PREVIEW_META = 2014;

const COLORREF kBg = RGB(245, 246, 248);
const COLORREF kText = RGB(35, 35, 35);

struct ResolvedLabels {
    std::wstring title;
    std::wstring open;
    std::wstring cancel;
    std::wstring selectFolder;
    std::wstring up;
    std::wstring newFolder;
    std::wstring home;
    std::wstring refresh;
    std::wstring fileName;
    std::wstring folderColumn;
    std::wstring fileColumn;
    std::wstring sizeColumn;
    std::wstring dateColumn;
    std::wstring filterLabel;
    std::wstring addressLabel;
    std::wstring previewDimensions;
    std::wstring previewFormat;
    std::wstring previewDpi;
    std::wstring saveAsTitle;
    std::wstring overwriteExisting;
    std::wstring changeSuffix;
    std::wstring overwriteTitle;
    std::wstring overwriteText;
    std::wstring yes;
    std::wstring no;
    std::wstring suffixTitle;
    std::wstring suffixText;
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
    HWND hFilterCombo;
    HWND hPreview;
    HWND hPreviewMeta;
    HWND hUp;
    HWND hNew;
    HWND hHome;
    HWND hRefresh;
    HWND hOpen;
    HWND hCancel;
    HFONT hFont;
    HFONT hBold;
    HBRUSH hBgBrush;
    ResolvedLabels lab;
    std::wstring currentDir;
    std::wstring initialDir;
    std::wstring acceptedPath;
    std::wstring filterSpec;
    std::wstring filterText;
    std::vector<NSBFilePickerFilter> filters;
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
    ULONG_PTR gdiplusToken = 0;
    Gdiplus::Bitmap* previewBitmap = nullptr;
    double previewScale = 1.0;
    int previewPanX = 0;
    int previewPanY = 0;
    bool previewDragging = false;
    POINT previewDragStart = {};
    bool suffixPromptPending = false;
    std::wstring previewName;
    std::wstring previewSize;
    std::wstring previewDate;
    std::wstring previewDimensions;
    std::wstring previewFormat;
    std::wstring previewDpi;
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

std::wstring NormalizeFilterPatterns(const std::wstring& patterns) {
    std::wstring result = patterns;
    if (result.empty()) return L"*.*";
    return result;
}

bool WildcardsContainExtension(const std::wstring& patterns, const std::wstring& ext) {
    if (patterns.empty() || ext.empty()) return false;
    size_t start = 0;
    while (start <= patterns.size()) {
        size_t end = patterns.find(L';', start);
        if (end == std::wstring::npos) end = patterns.size();
        std::wstring pattern = patterns.substr(start, end - start);
        while (!pattern.empty() && iswspace(pattern.front())) pattern.erase(pattern.begin());
        while (!pattern.empty() && iswspace(pattern.back())) pattern.pop_back();
        if (pattern.size() > 1 && pattern.front() == L'*') {
            std::wstring suffix = pattern.substr(1);
            std::wstring lowerSuffix = suffix;
            std::wstring lowerExt = ext;
            for (wchar_t& c : lowerSuffix) c = (wchar_t)towlower(c);
            for (wchar_t& c : lowerExt) c = (wchar_t)towlower(c);
            if (lowerSuffix == lowerExt) return true;
        }
        if (end == patterns.size()) break;
        start = end + 1;
    }
    return false;
}

std::wstring FirstExtension(const std::wstring& patterns) {
    size_t start = 0;
    while (start < patterns.size()) {
        size_t end = patterns.find(L';', start);
        if (end == std::wstring::npos) end = patterns.size();
        std::wstring pattern = patterns.substr(start, end - start);
        size_t star = pattern.find(L'*');
        if (star != std::wstring::npos) {
            std::wstring ext = pattern.substr(star + 1);
            while (!ext.empty() && iswspace(ext.front())) ext.erase(ext.begin());
            if (!ext.empty()) return ext;
        }
        start = end + 1;
    }
    return L".";
}

void ApplySuffix(std::wstring& name, const std::wstring& patterns) {
    std::wstring ext = FirstExtension(patterns);
    if (ext.empty() || ext == L".") return;
    size_t dot = name.find_last_of(L'.');
    size_t slash = name.find_last_of(L"\\/");
    if (dot != std::wstring::npos &&
        (slash == std::wstring::npos || dot > slash))
        name.erase(dot);
    name += ext;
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
    st->lab.saveAsTitle = Pick(l.saveAsTitle, L"Save As");
    st->lab.title = Pick(l.title, folder ? L"Select Folder" : L"Open");
    if (st->opt->saveAs)
        st->lab.title = st->lab.saveAsTitle.empty()
            ? L"Save As"
            : st->lab.saveAsTitle;
    st->lab.open = Pick(l.open, L"Open");
    st->lab.cancel = Pick(l.cancel, L"Cancel");
    st->lab.selectFolder = Pick(l.selectFolder, L"Select Folder");
    st->lab.up = Pick(l.up, L"Up");
    st->lab.newFolder = Pick(l.newFolder, L"New Folder");
    st->lab.home = Pick(l.home, L"Home");
    st->lab.refresh = Pick(l.refresh, L"Refresh");
    st->lab.fileName = Pick(l.fileName, L"File name:");
    st->lab.folderColumn = Pick(l.folderColumn, L"Folders");
    st->lab.fileColumn = Pick(l.fileColumn, L"Name");
    st->lab.sizeColumn = Pick(l.sizeColumn, L"Size");
    st->lab.sizeColumn = Pick(l.sizeColumn, L"Size");
    st->lab.dateColumn = Pick(l.dateColumn, L"Modified");
    st->lab.filterLabel = Pick(l.filterLabel, L"File type:");
    st->lab.addressLabel = Pick(l.addressLabel, L"Address:");
    st->lab.previewDimensions = Pick(l.previewDimensions, L"Dimensions:");
    st->lab.previewFormat = Pick(l.previewFormat, L"Format:");
    st->lab.previewDpi = Pick(l.previewDpi, L"Resolution:");
    st->lab.overwriteExisting = Pick(l.overwriteExisting, L"Prompt before overwriting");
    st->lab.changeSuffix = Pick(l.changeSuffix, L"Change suffix to match selected type");
    st->lab.overwriteTitle = Pick(l.overwriteTitle, L"Overwrite file?");
    st->lab.overwriteText = Pick(l.overwriteText, L"The file already exists. Overwrite it?");
    st->lab.yes = Pick(l.yes, L"Yes");
    st->lab.no = Pick(l.no, L"No");
    st->lab.suffixTitle = Pick(l.suffixTitle, L"Change file suffix?");
    st->lab.suffixText = Pick(l.suffixText, L"The suffix will be changed to match the selected file type.");
    st->lab.overwriteTitle = Pick(l.overwriteTitle, L"Overwrite file?");
    st->lab.overwriteText = Pick(l.overwriteText, L"The file already exists. Overwrite it?");
}

void Finish(PickerState* st, bool accepted);
void Accept(PickerState* st);

void ClearPreview(PickerState* st);
void LoadPreview(PickerState* st, const std::wstring& name);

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
        Accept(st);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

bool LoadDirectory(PickerState* st, const std::wstring& raw) {
    std::wstring dir = NormalizeDir(raw);
    if (!DirectoryExists(dir)) return false;
    st->currentDir = dir;
    SetWindowTextW(st->hAddress, dir.c_str());
    SendMessageW(st->hAddress, EM_SETSEL, 0, 0);
    SendMessageW(st->hAddress, EM_SCROLLCARET, 0, 0);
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
    if (!files.empty()) {
        int firstFile = 0;
        ListView_SetItemState(st->hFileList, firstFile, LVIS_SELECTED | LVIS_FOCUSED,
                              LVIS_SELECTED | LVIS_FOCUSED);
        if (!st->opt->saveAs)
            SetWindowTextW(st->hFileName, files[0].name.c_str());
        st->previewName = files[0].name;
        st->previewSize = files[0].size;
        st->previewDate = files[0].date;
        LoadPreview(st, files[0].name);
    } else {
        SetWindowTextW(st->hFileName, L"");
        ClearPreview(st);
    }
    if (st->hFolderScroll) msb_sync(st->hFolderScroll);
    if (st->hFileScroll) msb_sync(st->hFileScroll);

    st->loading = false;
    InvalidateRect(st->hwnd, nullptr, TRUE);
    return true;
}

LRESULT CALLBACK PickerButtonSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                      UINT_PTR id, DWORD_PTR);

LRESULT CALLBACK PreviewSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR ref);

void ClearPreview(PickerState* st) {
    if (st->previewBitmap) {
        delete st->previewBitmap;
        st->previewBitmap = nullptr;
    }
    st->previewScale = 1.0;
    st->previewPanX = 0;
    st->previewPanY = 0;
    st->previewName.clear();
    st->previewSize.clear();
    st->previewDate.clear();
    st->previewDimensions.clear();
    st->previewFormat.clear();
    st->previewDpi.clear();
    if (st->hPreview) InvalidateRect(st->hPreview, nullptr, TRUE);
    if (st->hPreviewMeta) InvalidateRect(st->hPreviewMeta, nullptr, TRUE);
}

void LoadPreview(PickerState* st, const std::wstring& name) {
    ClearPreview(st);
    if (name.empty()) return;
    std::wstring path = JoinPath(st->currentDir, name);
    st->previewName = name;
    WIN32_FILE_ATTRIBUTE_DATA attrs = {};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attrs)) {
        ULONGLONG size = ((ULONGLONG)attrs.nFileSizeHigh << 32) | attrs.nFileSizeLow;
        if (size < 1024)
            st->previewSize = std::to_wstring(size) + L" B";
        else if (size < 1024ULL * 1024ULL)
            st->previewSize = std::to_wstring(size / 1024) + L" KB";
        else if (size < 1024ULL * 1024ULL * 1024ULL)
            st->previewSize = std::to_wstring(size / (1024ULL * 1024ULL)) + L" MB";
        else
            st->previewSize = std::to_wstring(size / (1024ULL * 1024ULL * 1024ULL)) + L" GB";
        st->previewDate = FormatDate(attrs.ftLastWriteTime);
    }
    std::wstring ext = path;
    size_t dot = ext.find_last_of(L'.');
    if (dot != std::wstring::npos) ext = ext.substr(dot + 1);
    for (wchar_t& c : ext) c = (wchar_t)towlower(c);
    if (!ext.empty()) {
        st->previewFormat = ext;
        for (wchar_t& c : st->previewFormat) c = (wchar_t)towupper(c);
        st->previewFormat += L" file";
    }

    if (ext == L"svg" || ext == L"svgz") {
        int utfLen = WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (utfLen > 1) {
            std::string narrow(utfLen, '\0');
            WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, &narrow[0], utfLen, nullptr, nullptr);
            NSVGimage* image = nsvgParseFromFile(narrow.c_str(), "px", 96.0f);
            if (image) {
                st->previewFormat = L"SVG";
                st->previewDimensions = std::to_wstring((int)(image->width + 0.5f)) +
                                         L" x " + std::to_wstring((int)(image->height + 0.5f));
                st->previewDpi = L"96 DPI";
                NSVGrasterizer* rasterizer = nsvgCreateRasterizer();
                if (rasterizer) {
                    int iw = (int)(image->width + 0.5f);
                    int ih = (int)(image->height + 0.5f);
                    if (iw < 1) iw = 1;
                    if (ih < 1) ih = 1;
                    if (iw > 4096) { ih = (int)(ih * 4096.0f / iw); iw = 4096; }
                    if (ih > 4096) { iw = (int)(iw * 4096.0f / ih); ih = 4096; }
                    std::vector<unsigned char> pixels((size_t)iw * ih * 4, 0);
                    nsvgRasterize(rasterizer, image, 0, 0, 1.0f,
                                  pixels.data(), iw, ih, iw * 4);
                    st->previewBitmap = new Gdiplus::Bitmap(iw, ih, PixelFormat32bppARGB);
                    Gdiplus::Rect rect(0, 0, iw, ih);
                    Gdiplus::BitmapData data = {};
                    if (st->previewBitmap->LockBits(&rect, Gdiplus::ImageLockModeWrite,
                                                    PixelFormat32bppARGB, &data) == Gdiplus::Ok) {
                        for (int y = 0; y < ih; ++y) {
                            unsigned char* dst = (unsigned char*)data.Scan0 + y * data.Stride;
                            const unsigned char* src = pixels.data() + (size_t)y * iw * 4;
                            for (int x = 0; x < iw; ++x) {
                                unsigned char r = src[x * 4 + 0];
                                unsigned char g = src[x * 4 + 1];
                                unsigned char b = src[x * 4 + 2];
                                unsigned char a = src[x * 4 + 3];
                                dst[x * 4 + 0] = b;
                                dst[x * 4 + 1] = g;
                                dst[x * 4 + 2] = r;
                                dst[x * 4 + 3] = a;
                            }
                        }
                        st->previewBitmap->UnlockBits(&data);
                    }
                    nsvgDeleteRasterizer(rasterizer);
                }
                nsvgDelete(image);
            }
        }
    } else {
        st->previewBitmap = Gdiplus::Bitmap::FromFile(path.c_str());
        if (st->previewBitmap && st->previewBitmap->GetLastStatus() != Gdiplus::Ok) {
            delete st->previewBitmap;
            st->previewBitmap = nullptr;
        } else if (st->previewBitmap) {
            st->previewDimensions = std::to_wstring(st->previewBitmap->GetWidth()) +
                                    L" x " + std::to_wstring(st->previewBitmap->GetHeight());
            std::wstring format;
            if (ext == L"png") format = L"PNG";
            else if (ext == L"jpg" || ext == L"jpeg") format = L"JPEG";
            else if (ext == L"gif") format = L"GIF";
            else if (ext == L"bmp" || ext == L"dib") format = L"BMP";
            else if (ext == L"tif" || ext == L"tiff") format = L"TIFF";
            else if (ext == L"webp") format = L"WebP";
            else if (ext == L"psd") format = L"PSD";
            else if (ext == L"tga") format = L"TGA";
            else if (ext == L"pcx") format = L"PCX";
            else if (ext == L"miff") format = L"MIFF";
            else if (ext == L"ppm" || ext == L"pgm" || ext == L"pbm" || ext == L"pnm")
                format = L"PNM";
            else format = ext.empty() ? L"Image" : ext;
            st->previewFormat = format;
            wchar_t dpi[64];
            swprintf(dpi, 64, L"%.0f x %.0f DPI",
                     st->previewBitmap->GetHorizontalResolution(),
                     st->previewBitmap->GetVerticalResolution());
            st->previewDpi = dpi;
        }
    }
    if (st->hPreview) InvalidateRect(st->hPreview, nullptr, TRUE);
    if (st->hPreviewMeta) InvalidateRect(st->hPreviewMeta, nullptr, TRUE);
}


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
    st->hHome = CreateWindowExW(0, L"BUTTON", st->lab.home.c_str(), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_HOME, inst, nullptr);
    st->hRefresh = CreateWindowExW(0, L"BUTTON", st->lab.refresh.c_str(), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_REFRESH, inst, nullptr);
    st->hAddress = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT,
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

    st->hPreview = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_PREVIEW, inst, nullptr);
    st->hPreviewMeta = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_PREVIEW_META, inst, nullptr);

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
    if (st->opt->saveAs) {
        if (st->opt->initialFileName && *st->opt->initialFileName)
            SetWindowTextW(st->hFileName, st->opt->initialFileName);
        else
            SetWindowTextW(st->hFileName, L"untitled");
    }
    SendMessageW(st->hFileName, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(6, 6));
    st->hFilterLabel = CreateWindowExW(0, L"STATIC", st->lab.filterLabel.c_str(),
        WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_FILTER_LABEL, inst, nullptr);
    st->hFilterCombo = CreateWindowExW(WS_EX_CLIENTEDGE, WC_COMBOBOXW, L"",
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL,
        0, 0, 0, 0, st->hwnd, (HMENU)(INT_PTR)IDC_FILTER, inst, nullptr);
    st->filters.clear();
    if (st->opt->filters && st->opt->filterCount > 0) {
        for (DWORD i = 0; i < st->opt->filterCount; ++i)
            st->filters.push_back(st->opt->filters[i]);
    } else if (st->opt->filter && *st->opt->filter) {
        st->filters.push_back({
            st->opt->filter,
            ExtractFilterSpec(st->opt->filter)
        });
    } else {
        st->filters.push_back({ L"All Files", L"*.*" });
    }
    for (const NSBFilePickerFilter& filter : st->filters)
        SendMessageW(st->hFilterCombo, CB_ADDSTRING, 0,
                     (LPARAM)filter.label.c_str());
    int initialFilter = 0;
    if (st->opt->saveAs && st->opt->initialFileName) {
        std::wstring initialName = st->opt->initialFileName;
        size_t dot = initialName.find_last_of(L'.');
        std::wstring ext = dot == std::wstring::npos
            ? std::wstring()
            : initialName.substr(dot);
        for (wchar_t& c : ext) c = (wchar_t)towlower(c);
        for (int i = 0; i < (int)st->filters.size(); ++i) {
            if (WildcardsContainExtension(st->filters[i].patterns, ext)) {
                initialFilter = i;
                break;
            }
        }
    }
    SendMessageW(st->hFilterCombo, CB_SETCURSEL, initialFilter, 0);
    st->filterSpec = NormalizeFilterPatterns(st->filters[initialFilter].patterns);

    const wchar_t* openText = st->opt->selectFolder
        ? st->lab.selectFolder.c_str()
        : st->opt->saveAs ? st->lab.saveAsTitle.c_str() : st->lab.open.c_str();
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
    if (st->hHome) {
        SetWindowTextW(st->hHome, L"\U0001F3E0");
        std::wstring* tipText = new std::wstring(st->lab.home);
        SetPropW(st->hHome, L"PickerCustomTipText", (HANDLE)tipText);
    }
    addIconButtonTip(st->hRefresh, 238, st->lab.refresh);

    HWND controls[] = { st->hAddress, st->hFolderList, st->hFileList, st->hPreview, st->hPreviewMeta,
                        st->hFileName, st->hFileNameLabel, st->hFilterLabel, st->hFilterCombo };
    for (HWND c : controls) SendMessageW(c, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hOpen, WM_SETFONT, (WPARAM)st->hBold, TRUE);
    SendMessageW(st->hCancel, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hUp, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hNew, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hHome, WM_SETFONT, (WPARAM)st->hFont, TRUE);
    SendMessageW(st->hRefresh, WM_SETFONT, (WPARAM)st->hFont, TRUE);

    for (HWND button : { st->hUp, st->hNew, st->hHome, st->hRefresh, st->hOpen, st->hCancel })
        if (button) SetWindowSubclass(button, PickerButtonSubclass, 1, (DWORD_PTR)st);

    if (st->hPreview)
        SetWindowSubclass(st->hPreview, PreviewSubclassProc, 3, (DWORD_PTR)st);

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

    if (dis->CtlID == IDC_HOME) {
        HFONT glyphFont = CreateFontW(-28, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI Symbol");
        HFONT oldFont = (HFONT)SelectObject(dis->hDC, glyphFont);
        DrawTextW(dis->hDC, text, -1, &rc,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dis->hDC, oldFont);
        DeleteObject(glyphFont);
        return;
    }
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
    tr.bottom -= 2;
    DrawTextW(dis->hDC, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dis->hDC, oldFont);
}

LRESULT CALLBACK PreviewSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR ref) {
    PickerState* st = (PickerState*)ref;
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc = {};
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);

        HPEN border = CreatePen(PS_SOLID, 1, RGB(170, 170, 170));
        HPEN oldPen = (HPEN)SelectObject(dc, border);
        HBRUSH oldBrush = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(border);

        if (st && st->previewBitmap) {
            Gdiplus::Graphics graphics(dc);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            UINT iw = st->previewBitmap->GetWidth();
            UINT ih = st->previewBitmap->GetHeight();
            int cw = rc.right - rc.left - 10;
            int ch = rc.bottom - rc.top - 10;
            if (iw > 0 && ih > 0 && cw > 0 && ch > 0) {
                double fit = (double)cw / iw;
                if ((double)ch / ih < fit) fit = (double)ch / ih;
                double scale = fit * st->previewScale;
                int dw = (int)(iw * scale + 0.5);
                int dh = (int)(ih * scale + 0.5);
                int x = rc.left + (rc.right - rc.left - dw) / 2 + st->previewPanX;
                int y = rc.top + (rc.bottom - rc.top - dh) / 2 + st->previewPanY;
                graphics.DrawImage(st->previewBitmap, x, y, dw, dh);
            }
        } else {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(120, 120, 120));
            HFONT oldFont = (HFONT)SelectObject(dc, st ? st->hFont : GetStockObject(DEFAULT_GUI_FONT));
            DrawTextW(dc, L"No preview", -1, &rc,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, oldFont);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (st && st->previewBitmap && (LOWORD(wp) & MK_CONTROL) != 0) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (delta > 0)
                st->previewScale *= 1.15;
            else
                st->previewScale /= 1.15;
            if (st->previewScale < 0.10) st->previewScale = 0.10;
            if (st->previewScale > 20.0) st->previewScale = 20.0;
            InvalidateRect(hwnd, nullptr, TRUE);
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        if (st && st->previewBitmap) {
            st->previewDragging = true;
            st->previewDragStart.x = (short)LOWORD(lp);
            st->previewDragStart.y = (short)HIWORD(lp);
            SetCapture(hwnd);
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
        }
        return 0;
    case WM_MOUSEMOVE:
        if (st && st->previewDragging) {
            int x = (short)LOWORD(lp);
            int y = (short)HIWORD(lp);
            st->previewPanX += x - st->previewDragStart.x;
            st->previewPanY += y - st->previewDragStart.y;
            st->previewDragStart.x = x;
            st->previewDragStart.y = y;
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (st && st->previewDragging) {
            st->previewDragging = false;
            ReleaseCapture();
        }
        return 0;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, PreviewSubclassProc, id);
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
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
    int toolbarH = 2 * btnH + 26;
    int bottomH = 190;
    int upW = 44;
    int newW = 44;
    int homeW = 44;
    int refreshW = 44;
    int addrY = 8;
    int addrH = 48;
    MoveWindow(st->hUp, margin, addrY, upW, btnH, TRUE);
    MoveWindow(st->hNew, margin + upW + gap, addrY, newW, btnH, TRUE);
    MoveWindow(st->hHome, margin + upW + newW + gap * 2, addrY, homeW, btnH, TRUE);
    MoveWindow(st->hRefresh, margin + upW + newW + homeW + gap * 3, addrY, refreshW, btnH, TRUE);
    MoveWindow(st->hAddress, margin, 8 + btnH + gap, W - 2 * margin, addrH, TRUE);

    int midTop = toolbarH + margin;
    int bottomTop = H - bottomH - margin;
    int midH = bottomTop - midTop;
    if (midH < 80) midH = 80;
    int availableW = W - 3 * margin - 16;
    int leftW = availableW * 25 / 100;
    int previewW = availableW * 35 / 100;
    int rightW = availableW - leftW - previewW;
    if (leftW < 180) leftW = 180;
    if (rightW < 220) {
        rightW = 220;
        previewW = availableW - leftW - rightW;
    }
    if (previewW < 140) previewW = 140;
    if (st->opt->selectFolder) {
        MoveWindow(st->hFolderList, margin, midTop,
                   W - 2 * margin, midH, TRUE);
        ShowWindow(st->hFileList, SW_HIDE);
        ShowWindow(st->hPreview, SW_HIDE);
        ShowWindow(st->hPreviewMeta, SW_HIDE);
    } else {
        MoveWindow(st->hFolderList, margin, midTop, leftW, midH, TRUE);
        int rightX = margin + leftW + 8;
        MoveWindow(st->hFileList, rightX, midTop, rightW, midH, TRUE);
        int previewX = rightX + rightW + 8;
        int previewH = midH * 50 / 100;
        MoveWindow(st->hPreview, previewX, midTop, previewW, previewH - 2, TRUE);
        MoveWindow(st->hPreviewMeta, previewX, midTop + previewH,
                   previewW, midH - previewH, TRUE);
        ShowWindow(st->hFileList, SW_SHOW);
        ShowWindow(st->hPreview, SW_SHOW);
        ShowWindow(st->hPreviewMeta, SW_SHOW);
    }

    int by = H - bottomH + 12;
    if (st->opt->selectFolder) {
        ShowWindow(st->hFileNameLabel, SW_HIDE);
        ShowWindow(st->hFileName, SW_HIDE);
        ShowWindow(st->hFilterLabel, SW_HIDE);
        ShowWindow(st->hFilterCombo, SW_HIDE);
        ShowWindow(st->hPreview, SW_HIDE);
        ShowWindow(st->hPreviewMeta, SW_HIDE);
    } else {
        ShowWindow(st->hFileNameLabel, SW_SHOW);
        ShowWindow(st->hFileName, SW_SHOW);
        ShowWindow(st->hFilterLabel, SW_SHOW);
        ShowWindow(st->hFilterCombo, SW_SHOW);
        ShowWindow(st->hPreview, SW_SHOW);
        ShowWindow(st->hPreviewMeta, SW_SHOW);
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
        MoveWindow(st->hFileNameLabel, margin, by, nameLabelW, 48, TRUE);
        MoveWindow(st->hFileName, margin + nameLabelW + gap, by,
                   nameEditW, 48, TRUE);
        int filterLabelW = nameLabelSz.cx + 24;
        HDC filterDc = GetDC(st->hwnd);
        HFONT filterOld = (HFONT)SelectObject(filterDc, st->hFont);
        SIZE filterLabelSz = {};
        GetTextExtentPoint32W(filterDc, st->lab.filterLabel.c_str(),
                              (int)st->lab.filterLabel.size(), &filterLabelSz);
        SelectObject(filterDc, filterOld);
        ReleaseDC(st->hwnd, filterDc);
        filterLabelW = filterLabelSz.cx + 12;
        MoveWindow(st->hFilterLabel,
                   margin, by + 54, filterLabelW, 48, TRUE);
        MoveWindow(st->hFilterCombo,
                   margin + filterLabelW + gap, by + 54,
                   W - 2 * margin - filterLabelW - gap, 48, TRUE);
    }

    int openW = MeasureOwnerButton(st, st->opt->selectFolder
        ? st->lab.selectFolder
        : st->opt->saveAs ? st->lab.saveAsTitle : st->lab.open);
    int cancelW = MeasureOwnerButton(st, st->lab.cancel);
    int actionY;
    if (st->opt->selectFolder) {
        actionY = H - bottomH + (bottomH - btnH) / 2;
    } else if (st->opt->saveAs) {
        actionY = H - 48;
    } else {
        int comboTop = by + 54;
        int comboBottom = comboTop + 48;
        int bottomMargin = 18;
        actionY = comboBottom + ((H - bottomMargin - comboBottom - btnH) / 2);
    }
    int totalActionW = openW + gap + cancelW;
    int actionCenterX = (W - totalActionW) / 2;
    int cancelX = actionCenterX + openW + gap;
    int openX = actionCenterX;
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

struct ConfirmState {
    std::wstring title;
    std::wstring text;
    std::wstring yes;
    std::wstring no;
    bool answer;
};

LRESULT CALLBACK ConfirmWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ConfirmState* confirm = (ConfirmState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        confirm = (ConfirmState*)((CREATESTRUCTW*)lp)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)confirm);
        CreateWindowExW(0, L"BUTTON", confirm->yes.c_str(),
                        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                        0, 0, 96, 36, hwnd, (HMENU)1, GetModuleHandleW(nullptr), nullptr);
        CreateWindowExW(0, L"BUTTON", confirm->no.c_str(),
                        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                        0, 0, 96, 36, hwnd, (HMENU)2, GetModuleHandleW(nullptr), nullptr);
        return 0;
    }
    case WM_SIZE: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        HWND yes = GetDlgItem(hwnd, 1);
        HWND no = GetDlgItem(hwnd, 2);
        int gap = 12;
        int bw = 96;
        int total = bw * 2 + gap;
        int x = (rc.right - rc.left - total) / 2;
        MoveWindow(yes, x, rc.bottom - 48, bw, 36, TRUE);
        MoveWindow(no, x + bw + gap, rc.bottom - 48, bw, 36, TRUE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        if (confirm) {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, kText);
            RECT tr = { 18, 18, rc.right - 18, rc.bottom - 58 };
            DrawTextW(dc, confirm->text.c_str(), -1, &tr,
                      DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT dis = (LPDRAWITEMSTRUCT)lp;
        COLORREF base = dis->CtlID == 1
            ? RGB(175, 215, 175)
            : RGB(235, 175, 175);
        HBRUSH brush = CreateSolidBrush(base);
        FillRect(dis->hDC, &dis->rcItem, brush);
        DeleteObject(brush);
        HBRUSH oldBrush = (HBRUSH)SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(120, 124, 130));
        HPEN oldPen = (HPEN)SelectObject(dis->hDC, pen);
        Rectangle(dis->hDC, dis->rcItem.left, dis->rcItem.top,
                  dis->rcItem.right, dis->rcItem.bottom);
        SelectObject(dis->hDC, oldPen);
        SelectObject(dis->hDC, oldBrush);
        DeleteObject(pen);
        wchar_t text[128];
        GetWindowTextW(dis->hwndItem, text, 128);
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, kText);
        DrawTextW(dis->hDC, text, -1, &dis->rcItem,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return TRUE;
    }
    case WM_COMMAND:
        if (confirm && (LOWORD(wp) == 1 || LOWORD(wp) == 2)) {
            confirm->answer = LOWORD(wp) == 1;
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_CLOSE:
        if (confirm) confirm->answer = false;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool ShowConfirm(PickerState* st, const std::wstring& title, const std::wstring& text) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ConfirmWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"NSBFilePickerConfirm";
        RegisterClassExW(&wc);
        registered = true;
    }
    ConfirmState confirm{ title, text, st->lab.yes, st->lab.no, false };
    HDC dc = GetDC(nullptr);
    UINT dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    if (!dpi) dpi = 96;
    int w = MulDiv(420, dpi, 96);
    int h = MulDiv(180, dpi, 96);
    RECT pr;
    GetWindowRect(st->hwnd, &pr);
    int x = pr.left + ((pr.right - pr.left) - w) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - h) / 2;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"NSBFilePickerConfirm",
                               title.c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                               x, y, w, h, st->hwnd, nullptr, GetModuleHandleW(nullptr), &confirm);
    if (!dlg) return false;
    EnableWindow(st->hwnd, FALSE);
    MSG msg;
    while (IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(st->hwnd, TRUE);
    SetForegroundWindow(st->hwnd);
    return confirm.answer;
}

void Finish(PickerState* st, bool accepted) {
    if (!st || st->done) return;
    HideTooltip();
    st->done = true;
    st->accepted = accepted;
    if (st->hwnd) DestroyWindow(st->hwnd);
}

void Accept(PickerState* st) {
    if (st->opt->selectFolder) {
        if (!DirectoryExists(st->currentDir)) return;
        Finish(st, true);
        return;
    }
    if (st->opt->saveAs) {
        std::wstring name = GetText(st->hFileName);
        if (name.empty()) return;
        if (!st->filters.empty()) {
            int sel = (int)SendMessageW(st->hFilterCombo, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)st->filters.size())
                ApplySuffix(name, st->filters[sel].patterns);
        }
        if (st->suffixPromptPending &&
            !ShowConfirm(st, st->lab.suffixTitle, st->lab.suffixText))
            return;
        st->suffixPromptPending = false;
        std::wstring path = name.find(L'\\') != std::wstring::npos ||
                            name.find(L'/') != std::wstring::npos
            ? FullPath(name)
            : JoinPath(st->currentDir, name);
        DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES &&
            !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            if (!ShowConfirm(st, st->lab.overwriteTitle, st->lab.overwriteText))
                return;
        }
        SetWindowTextW(st->hFileName, name.c_str());
        st->acceptedPath = FullPath(path);
        Finish(st, true);
        return;
    }
    std::wstring name;
    int sel = ListView_GetNextItem(st->hFileList, -1, LVNI_SELECTED);
    if (sel >= 0)
        name = ListViewText(st->hFileList, sel, 0);
    if (name.empty())
        name = GetText(st->hFileName);
    if (name.empty()) return;
    std::wstring path;
    if (name.find(L'\\') != std::wstring::npos ||
        name.find(L'/') != std::wstring::npos)
        path = FullPath(name);
    else
        path = JoinPath(st->currentDir, name);
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY))
        return;
    SetWindowTextW(st->hFileName, name.c_str());
    st->acceptedPath = FullPath(path);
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
        if (st) {
            LPDRAWITEMSTRUCT dis = (LPDRAWITEMSTRUCT)lp;
            if (dis->CtlType == ODT_BUTTON) {
                DrawOwnerButton(dis, st);
                return TRUE;
            }
            if (dis->CtlType == ODT_STATIC && dis->CtlID == IDC_PREVIEW) {
                RECT rc = dis->rcItem;
                HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
                FillRect(dis->hDC, &rc, bg);
                DeleteObject(bg);
                HPEN border = CreatePen(PS_SOLID, 1, RGB(170, 170, 170));
                HPEN oldPen = (HPEN)SelectObject(dis->hDC, border);
                HBRUSH oldBrush = (HBRUSH)SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
                Rectangle(dis->hDC, rc.left, rc.top, rc.right, rc.bottom);
                SelectObject(dis->hDC, oldBrush);
                SelectObject(dis->hDC, oldPen);
                DeleteObject(border);

                if (st->previewBitmap) {
                    Gdiplus::Graphics graphics(dis->hDC);
                    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
                    UINT iw = st->previewBitmap->GetWidth();
                    UINT ih = st->previewBitmap->GetHeight();
                    int cw = rc.right - rc.left - 10;
                    int ch = rc.bottom - rc.top - 10;
                    if (iw > 0 && ih > 0 && cw > 0 && ch > 0) {
                        double fit = (double)cw / iw;
                        if ((double)ch / ih < fit) fit = (double)ch / ih;
                        double scale = fit * st->previewScale;
                        int dw = (int)(iw * scale + 0.5);
                        int dh = (int)(ih * scale + 0.5);
                        int x = rc.left + (rc.right - rc.left - dw) / 2 + st->previewPanX;
                        int y = rc.top + (rc.bottom - rc.top - dh) / 2 + st->previewPanY;
                        graphics.DrawImage(st->previewBitmap, x, y, dw, dh);
                    }
                } else {
                    SetBkMode(dis->hDC, TRANSPARENT);
                    SetTextColor(dis->hDC, RGB(120, 120, 120));
                    HFONT oldFont = (HFONT)SelectObject(dis->hDC, st->hFont);
                    DrawTextW(dis->hDC, L"No preview", -1, &rc,
                              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(dis->hDC, oldFont);
                }
                return TRUE;
            }
            if (dis->CtlType == ODT_STATIC && dis->CtlID == IDC_PREVIEW_META) {
                RECT rc = dis->rcItem;
                HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
                FillRect(dis->hDC, &rc, bg);
                DeleteObject(bg);

                HPEN line = CreatePen(PS_SOLID, 2, RGB(0, 0, 0));
                HPEN oldPen = (HPEN)SelectObject(dis->hDC, line);
                MoveToEx(dis->hDC, rc.left, rc.top, nullptr);
                LineTo(dis->hDC, rc.right, rc.top);
                SelectObject(dis->hDC, oldPen);
                DeleteObject(line);

                HPEN border = CreatePen(PS_SOLID, 1, RGB(170, 170, 170));
                oldPen = (HPEN)SelectObject(dis->hDC, border);
                HBRUSH oldBrush = (HBRUSH)SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
                Rectangle(dis->hDC, rc.left, rc.top, rc.right, rc.bottom);
                SelectObject(dis->hDC, oldBrush);
                SelectObject(dis->hDC, oldPen);
                DeleteObject(border);

                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, kText);
                HFONT oldFont = (HFONT)SelectObject(dis->hDC, st->hFont);
                RECT textRc = rc;
                InflateRect(&textRc, -10, -8);
                std::wstring meta;
                if (!st->previewName.empty()) {
                    meta = st->previewName;
                    if (!st->previewSize.empty())
                        meta += L"\r\n" + st->lab.sizeColumn + L": " + st->previewSize;
                    if (!st->previewDate.empty())
                        meta += L"\r\n" + st->lab.dateColumn + L": " + st->previewDate;
                    if (!st->previewDimensions.empty())
                        meta += L"\r\n" + st->lab.previewDimensions + L" " + st->previewDimensions;
                    if (!st->previewFormat.empty())
                        meta += L"\r\n" + st->lab.previewFormat + L" " + st->previewFormat;
                    if (!st->previewDpi.empty())
                        meta += L"\r\n" + st->lab.previewDpi + L" " + st->previewDpi;
                } else {
                    meta = L"No metadata";
                }
                DrawTextW(dis->hDC, meta.c_str(), -1, &textRc,
                          DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
                SelectObject(dis->hDC, oldFont);
                return TRUE;
            }
        }
        break;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == IDC_FILTER && code == CBN_SELCHANGE) {
            if (st) {
                int sel = (int)SendMessageW(st->hFilterCombo, CB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < (int)st->filters.size()) {
                    st->filterSpec = NormalizeFilterPatterns(st->filters[sel].patterns);
                    if (st->opt->saveAs) {
                        std::wstring name = GetText(st->hFileName);
                        if (!name.empty()) {
                            std::wstring oldName = name;
                            ApplySuffix(name, st->filters[sel].patterns);
                            if (name != oldName)
                                st->suffixPromptPending = true;
                            SetWindowTextW(st->hFileName, name.c_str());
                        }
                    }
                    LoadDirectory(st, st->currentDir);
                }
            }
            return 0;
        }
        if (code == BN_CLICKED) {
            if (id == IDC_UP) {
                if (st) LoadDirectory(st, ParentPath(st->currentDir));
                return 0;
            }
            if (id == IDC_NEW) {
                if (st) CreateNewFolder(st);
                return 0;
            }
            if (id == IDC_HOME) {
                if (st) {
                    wchar_t profile[MAX_PATH]{};
                    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr,
                                                   SHGFP_TYPE_CURRENT, profile)))
                        LoadDirectory(st, profile);
                }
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
                st->previewName = name;
                st->previewSize = ListViewText(st->hFileList, nv->iItem, 1);
                st->previewDate = ListViewText(st->hFileList, nv->iItem, 2);
                LoadPreview(st, name);
            }
            return 0;
        }
        if (nh->hwndFrom == st->hFileList && nh->code == NM_CLICK) {
            NMITEMACTIVATE* ia = (NMITEMACTIVATE*)lp;
            if (ia && ia->iItem >= 0) {
                std::wstring name = ListViewText(st->hFileList, ia->iItem, 0);
                SetWindowTextW(st->hFileName, name.c_str());
                st->previewName = name;
                st->previewSize = ListViewText(st->hFileList, ia->iItem, 1);
                st->previewDate = ListViewText(st->hFileList, ia->iItem, 2);
                LoadPreview(st, name);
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
                             st ? st->hHome : nullptr,
                             st ? st->hRefresh : nullptr }) {
            if (!button) continue;
            HICON icon = (HICON)GetPropW(button, L"PickerShellIcon");
            if (icon) DestroyIcon(icon);
            RemovePropW(button, L"PickerShellIcon");
        }
        // This modal picker owns only its own message loop; do not quit the
        // Img-Viewer application process when the picker window closes.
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
    labels->home = L"Home";
    labels->refresh = L"Refresh";
    labels->fileName = L"File name:";
    labels->folderColumn = L"Folders";
    labels->fileColumn = L"Name";
    labels->sizeColumn = L"Size";
    labels->dateColumn = L"Modified";
    labels->filterLabel = L"File type:";
    labels->addressLabel = L"Address:";
    labels->previewDimensions = L"Dimensions:";
    labels->previewFormat = L"Format:";
    labels->previewDpi = L"Resolution:";
    labels->saveAsTitle = L"Save As";
    labels->overwriteExisting = L"Prompt before overwriting";
    labels->changeSuffix = L"Change suffix to match selected type";
    labels->overwriteTitle = L"Overwrite file?";
    labels->overwriteText = L"The file already exists. Overwrite it?";
    labels->yes = L"Yes";
    labels->no = L"No";
    labels->suffixTitle = L"Change file suffix?";
    labels->suffixText = L"The suffix will be changed to match the selected file type.";
}

BOOL NSBFilePickerOpen(NSBFilePickerOptions* opt) {
    if (!opt) return FALSE;

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    Gdiplus::GdiplusStartupInput gdiplusStartupInput;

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
    Gdiplus::GdiplusStartup(&st.gdiplusToken, &gdiplusStartupInput, nullptr);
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
    int restoredWidth = opt->lastWidth;
    int defaultWidth = opt->selectFolder ? 450 : 1350;
    int W = opt->selectFolder
        ? MulDiv(defaultWidth, dpi, 96)
        : (restoredWidth > 0
            ? MulDiv(restoredWidth, dpi, 96)
            : MulDiv(defaultWidth, dpi, 96));
    int H = opt->lastHeight > 0
        ? MulDiv(opt->lastHeight, dpi, 96)
        : MulDiv(590, dpi, 96);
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

    ClearPreview(&st);
    if (st.gdiplusToken)
        Gdiplus::GdiplusShutdown(st.gdiplusToken);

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
            result = st.acceptedPath;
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
