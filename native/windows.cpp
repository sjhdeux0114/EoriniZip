#include "core.hpp"
#include "split_presets.hpp"
#include "archive_name.hpp"
#include "preferences.hpp"
#include "auto_updater.hpp"
#include "windows_updater.hpp"

#include "resource.h"
#include <windows.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <memory>
#include <thread>
#include <functional>
#include <stdexcept>
#include <commdlg.h>
#include "windows_integration.hpp"
#include "preview_window.hpp"
#include "windows_clipboard.hpp"
#include "windows_passwords.hpp"
#include <algorithm>
#include <chrono>
#include <map>
#include <fstream>
#include "ui_language.hpp"
namespace {
BOOL uiWindowText(HWND target,LPCWSTR value){auto translated=kz::ui::editable(target)?std::wstring(value?value:L""):kz::ui::label(value?value:L"");return SetWindowTextW(target,translated.c_str());}
BOOL uiDialogText(HWND target,int id,LPCWSTR value){auto control=GetDlgItem(target,id);return uiWindowText(control,value);}
int uiMessageBox(HWND owner,LPCWSTR value,LPCWSTR caption,UINT flags){auto message=kz::ui::label(value?value:L""),title=kz::ui::label(caption?caption:L"");return MessageBoxW(owner,message.c_str(),title.c_str(),flags);}
LRESULT uiDialogMessage(HWND target,int id,UINT message,WPARAM wp,LPARAM lp){
  if(lp&&(message==CB_ADDSTRING||(message==LB_ADDSTRING&&id==IDC_CATEGORIES))){auto translated=kz::ui::label(reinterpret_cast<LPCWSTR>(lp));return SendDlgItemMessageW(target,id,message,wp,reinterpret_cast<LPARAM>(translated.c_str()));}
  return SendDlgItemMessageW(target,id,message,wp,lp);
}
}
#define SetWindowTextW uiWindowText
#define SetDlgItemTextW uiDialogText
#define MessageBoxW uiMessageBox
#define SendDlgItemMessageW uiDialogMessage
namespace {
HWND progressWindow=nullptr, tree=nullptr;
HWND window, list, statusText, pathText, password, passwordLabel, logo, homeOpen, homeCreate;
HFONT font;
HIMAGELIST entryImages=nullptr;
int folderIcon=-1,fileIcon=-1;
HBRUSH footerBrush;
std::vector<HWND> workspace, controls;
std::unique_ptr<kz::Engine> engine;
std::thread worker;
std::function<void(std::string)> passwordRetry;
bool askArchivePassword(std::wstring& secret);
kz::fs::path archive;
int jobKind=0;
bool busy=false, home=true, onTop=false, statusVisible=true, treeVisible=true, buildingTree=false;
std::vector<kz::Entry> archiveEntries,visibleEntries;
std::vector<std::string> treePaths;
std::map<std::string,HTREEITEM> treeItems;
std::string currentFolder;
std::vector<kz::fs::path> clipboardRoots;
int sortColumn=0;bool sortAscending=true;HMENU recentMenu=nullptr;std::vector<kz::fs::path> recentFiles;
constexpr int RecentFirst=400,RecentClear=410;
int dpi=96;
using PreferencesData=kz::Preferences;
PreferencesData preferences;
kz::fs::path temporaryFolder,pendingTemporaryFolder;
const int codePages[]={0,949,932,936,950,1252,65001};
const char* creationFormats[]={"zip","7z","tar","zpaq","gzip","bzip2","xz","7z","wim","iso"};
const char* creationExtensions[]={"zip","7z","tar","zpaq","gz","bz2","xz","exe","wim","iso"};
const char* formatForIndex(int index){return creationFormats[std::clamp(index,0,9)];}
const char* extensionForIndex(int index){return creationExtensions[std::clamp(index,0,9)];}
COLORREF pendingTheme=RGB(240,179,21);
constexpr const wchar_t* preferencesKey=L"Software\\EoriniZip\\Preferences";
void loadPreferences() {
  wchar_t temp[32768]{};DWORD tempSize=sizeof(temp);
  if(RegGetValueW(HKEY_CURRENT_USER,preferencesKey,L"TemporaryFolder",RRF_RT_REG_SZ,nullptr,temp,&tempSize)==ERROR_SUCCESS&&kz::fs::is_directory(temp))temporaryFolder=temp;
  for(const auto& field:kz::preferenceFields()){
    std::wstring name(field.name,field.name+strlen(field.name));DWORD value=0,size=sizeof(value);
    if(RegGetValueW(HKEY_CURRENT_USER,preferencesKey,name.c_str(),RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS&&value<=static_cast<DWORD>(field.maximum))
      preferences.*(field.member)=static_cast<int>(value);
  }
  DWORD migrated=0,migratedSize=sizeof(migrated);
  if(RegGetValueW(HKEY_CURRENT_USER,preferencesKey,L"AutoUpdateMigrated",RRF_RT_REG_DWORD,nullptr,&migrated,&migratedSize)!=ERROR_SUCCESS){
    preferences.checkUpdates=1;
    HKEY key=nullptr;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,preferencesKey,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)==ERROR_SUCCESS){
      DWORD one=1;
      RegSetValueExW(key,L"CheckUpdates",0,REG_DWORD,reinterpret_cast<const BYTE*>(&one),sizeof(one));
      RegSetValueExW(key,L"AutoUpdateMigrated",0,REG_DWORD,reinterpret_cast<const BYTE*>(&one),sizeof(one));
      RegCloseKey(key);
    }
  }
  kz::ui::english=preferences.language==1;
}
bool savePreferences() {
  HKEY key;if(RegCreateKeyExW(HKEY_CURRENT_USER,preferencesKey,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)return false;
  bool ok=true;
  for(const auto& field:kz::preferenceFields()){
    std::wstring name(field.name,field.name+strlen(field.name));DWORD value=preferences.*(field.member);
    if(RegSetValueExW(key,name.c_str(),0,REG_DWORD,reinterpret_cast<const BYTE*>(&value),sizeof(value))!=ERROR_SUCCESS)ok=false;
  }
  RegCloseKey(key);return ok;
}
enum { Open=100, CreateFiles, CreateFolder, Extract, Test, Connect, Cancel, Refresh, Home, About, Exit, SelectAll, CopyNames, CloseArchive, SaveAs, OpenFolder, NewWindow, Topmost, ToggleStatus, AppFolder, HelpPage, IssuesPage, Website, FindFile, Preferences, ToggleTree, ColorSettings, ExtractSelected, ExtractSmart, ExtractTreeFolder, DecryptEasy, AddEntries, DeleteEntries, RenameEntry, DeleteArchive, DeleteArchivePermanent, NewAdminWindow, PreviewEntry, CopyFiles, PasteFiles, ExternalEdit, EditComment, ScanArchive, SavePassword, LoadPassword, DeletePassword, RecoverPassword, RepairZip, CheckUpdates, ToggleToolbar, ViewSettings, LastCommand=ViewSettings };
constexpr UINT Finished=WM_APP+1, Startup=WM_APP+2, UpdateCheckDone=WM_APP+3, UpdateProgressMsg=WM_APP+4, UpdateDownloadDone=WM_APP+5;
struct Result { std::vector<kz::Entry> entries; bool listing=false; std::string message; bool success=true; bool passwordNeeded=false; kz::fs::path previewFile,previewRoot,clipboardRoot,editFile,editRoot,editArchive; std::string editName,editPassword; uintmax_t editSize=0; kz::fs::file_time_type editStamp{}; std::string recoveredPassword; };
struct CreateRequest {
  std::vector<kz::fs::path> inputs;
  kz::fs::path output;
  kz::Options options;
  bool testAfter=false;
  std::wstring suggested;
};
int px(int v) { return MulDiv(v,dpi,96); }
typedef HRESULT (WINAPI *pfnSetWindowTheme)(HWND, LPCWSTR, LPCWSTR);
void applyModernTheme(HWND target) {
  static HMODULE hUxTheme = LoadLibraryW(L"uxtheme.dll");
  if(hUxTheme){
    static auto setWindowTheme = reinterpret_cast<pfnSetWindowTheme>(GetProcAddress(hUxTheme, "SetWindowTheme"));
    if(setWindowTheme) setWindowTheme(target, L"Explorer", nullptr);
  }
}

void applyViewPreferences(){
  const wchar_t* families[]={L"Segoe UI",L"Malgun Gothic",L"Gulim"};const int sizes[]={12,14,16,18,20};
  HFONT next=CreateFontW(-px(sizes[preferences.fontSize]),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,families[preferences.fontFamily]);
  if(next){EnumChildWindows(window,[](HWND child,LPARAM value)->BOOL{SendMessageW(child,WM_SETFONT,static_cast<WPARAM>(value),TRUE);return TRUE;},reinterpret_cast<LPARAM>(next));auto previous=font;font=next;if(previous)DeleteObject(previous);}
  const int widths[]={120,120,170,60};for(int column=1;column<5;++column)ListView_SetColumnWidth(list,column,(preferences.columnMask&(1<<(column-1)))?px(widths[column-1]):0);
}
std::wstring text(HWND control) {
  int n=GetWindowTextLengthW(control); std::wstring s(n+1,L'\0');
  GetWindowTextW(control,s.data(),n+1); s.resize(n); return s;
}
HWND control(const wchar_t* cls,const wchar_t* title,DWORD style,int id=0) {
  auto translated=kz::ui::label(title);
  HWND item=CreateWindowExW(0,cls,translated.c_str(),WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|style,0,0,1,1,window,reinterpret_cast<HMENU>(static_cast<intptr_t>(id)),nullptr,nullptr);
  SendMessageW(item,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE); return item;
}
std::vector<kz::fs::path> choose(bool folder,bool multiple=false,bool save=false,const std::wstring& name=L"",HWND owner=nullptr) {
  IFileDialog* dialog=nullptr;
  if(FAILED(CoCreateInstance(save?CLSID_FileSaveDialog:CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) throw std::runtime_error("파일 선택창을 열 수 없습니다.");
  DWORD flags; dialog->GetOptions(&flags); flags|=FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR;
  if(folder)flags|=FOS_PICKFOLDERS;
  if(multiple)flags|=FOS_ALLOWMULTISELECT;
  dialog->SetOptions(flags);
  if(!name.empty())dialog->SetFileName(name.c_str());
  std::vector<kz::fs::path> results;
  if(SUCCEEDED(dialog->Show(owner?owner:window))) {
    auto add=[&](IShellItem* item) {
      PWSTR p=nullptr; if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&p))) {results.emplace_back(p);CoTaskMemFree(p);}
    };
    if(multiple) {
      IFileOpenDialog* open=nullptr;
      if(SUCCEEDED(dialog->QueryInterface(IID_PPV_ARGS(&open)))) {
        IShellItemArray* items=nullptr;
        if(SUCCEEDED(open->GetResults(&items))) {
          DWORD count;items->GetCount(&count);
          for(DWORD i=0;i<count;++i){IShellItem* item=nullptr;if(SUCCEEDED(items->GetItemAt(i,&item))){add(item);item->Release();}}
          items->Release();
        }open->Release();
      }
    } else {IShellItem* item=nullptr;if(SUCCEEDED(dialog->GetResult(&item))){add(item);item->Release();}}
  }
  dialog->Release();return results;
}
void layout() {
  RECT r;GetClientRect(window,&r);int w=r.right,h=r.bottom;
  MoveWindow(homeOpen,w/2-px(162),h/2-px(75),px(160),px(130),TRUE);
  MoveWindow(homeCreate,w/2+px(2),h/2-px(75),px(160),px(130),TRUE);
  MoveWindow(logo,px(20),px(20),px(60),px(60),TRUE);
  MoveWindow(statusText,px(15),h-px(28),std::max(px(100),w-px(30)),px(24),TRUE);
  const int ids[]={Open,CreateFiles,CreateFolder,Extract,ExtractSelected,Test,Cancel,Refresh,Home};
  for(int i=0;i<9;++i){auto button=GetDlgItem(window,ids[i]+1000);MoveWindow(button,px(10+i*79),px(12),px(74),px(30),TRUE);ShowWindow(button,!home&&preferences.showToolbar?SW_SHOW:SW_HIDE);}
  const int offset=preferences.showToolbar?0:-42;
  MoveWindow(pathText,px(12),px(56+offset),w-px(24),px(24),TRUE);
  MoveWindow(passwordLabel,px(12),px(91+offset),px(70),px(24),TRUE);
  MoveWindow(password,px(85),px(86+offset),px(220),px(28),TRUE);
  int treeWidth=treeVisible?px(220):0;
  MoveWindow(tree,px(12),px(124+offset),px(212),std::max(px(60),h-px(170+offset)),TRUE);
  MoveWindow(list,px(12)+treeWidth,px(124+offset),std::max(px(100),w-px(24)-treeWidth),std::max(px(60),h-px(170+offset)),TRUE);
  ShowWindow(tree,!home&&treeVisible?SW_SHOW:SW_HIDE);
}
void showHome(bool value) {
  home=value;
  for(auto c:workspace)ShowWindow(c,value?SW_HIDE:SW_SHOW);
  for(auto c:{logo,homeOpen,homeCreate})ShowWindow(c,value?SW_SHOW:SW_HIDE);
  layout();InvalidateRect(window,nullptr,TRUE);
}
void updateDialog(HWND dialog) {
  int fmt=static_cast<int>(SendDlgItemMessageW(dialog,IDC_FORMAT,CB_GETCURSEL,0,0));
  bool tar=fmt==2, seven=fmt==1||fmt==7,stream=fmt>=4&&fmt<=6;
  EnableWindow(GetDlgItem(dialog,IDC_SPLIT),fmt==0||fmt==1);
  int selected=static_cast<int>(SendDlgItemMessageW(dialog,IDC_SPLIT,CB_GETCURSEL,0,0));
  EnableWindow(GetDlgItem(dialog,IDC_CUSTOM_SPLIT),(fmt==0||fmt==1)&&selected==static_cast<int>(kz::customSplitIndex));
  EnableWindow(GetDlgItem(dialog,IDC_PASSWORD),!tar&&!stream&&fmt<8);
  EnableWindow(GetDlgItem(dialog,IDC_LEVEL),!tar&&fmt<8);
  EnableWindow(GetDlgItem(dialog,IDC_HIDE_NAMES),seven);
  if(!seven)CheckDlgButton(dialog,IDC_HIDE_NAMES,BST_UNCHECKED);
}
void suggestOutput(HWND dialog,CreateRequest& request) {
  auto current=text(GetDlgItem(dialog,IDC_OUTPUT));
  if(!current.empty()&&current!=request.suggested)return;
  int fmt=static_cast<int>(SendDlgItemMessageW(dialog,IDC_FORMAT,CB_GETCURSEL,0,0));
  request.suggested=request.inputs.empty()?L"":kz::suggestedArchive(request.inputs,extensionForIndex(fmt)).wstring();
  SetDlgItemTextW(dialog,IDC_OUTPUT,request.suggested.c_str());
}
INT_PTR CALLBACK createProcedure(HWND dialog,UINT msg,WPARAM wp,LPARAM lp) {
  if(msg==WM_CTLCOLORDLG||msg==WM_CTLCOLORSTATIC){
    HDC hdc=(HDC)wp;SetBkMode(hdc,TRANSPARENT);return (INT_PTR)GetStockObject(WHITE_BRUSH);
  }
  auto request=reinterpret_cast<CreateRequest*>(GetWindowLongPtrW(dialog,DWLP_USER));
  if(msg==WM_INITDIALOG) {kz::ui::dialog(dialog);
    request=reinterpret_cast<CreateRequest*>(lp);SetWindowLongPtrW(dialog,DWLP_USER,lp);
    for(auto s:{L"ZIP",L"7Z",L"TAR",L"ZPAQ",L"GZIP (파일 하나)",L"BZIP2 (파일 하나)",L"XZ (파일 하나)",L"SFX (7Z 자체 해제 EXE)",L"WIM (비압축)",L"ISO (폴더 내용)"})SendDlgItemMessageW(dialog,IDC_FORMAT,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
    SendDlgItemMessageW(dialog,IDC_FORMAT,CB_SETCURSEL,0,0);
    for(const auto& preset:kz::splitPresets) {
      auto label=kz::widen(preset.label);SendDlgItemMessageW(dialog,IDC_SPLIT,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendDlgItemMessageW(dialog,IDC_SPLIT,CB_SETCURSEL,0,0);
    SendDlgItemMessageW(dialog,IDC_SPLIT,CB_SETMINVISIBLE,21,0);
    for(auto s:{L"압축하지 않음",L"빠르게",L"보통",L"최대로"})SendDlgItemMessageW(dialog,IDC_LEVEL,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
    SendDlgItemMessageW(dialog,IDC_LEVEL,CB_SETCURSEL,preferences.level,0);CheckDlgButton(dialog,IDC_TEST_AFTER,preferences.test?BST_CHECKED:BST_UNCHECKED);
    SendDlgItemMessageW(dialog,IDC_CUSTOM_SPLIT,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"예: 100m, 2g"));
    for(const auto& p:request->inputs)SendDlgItemMessageW(dialog,IDC_INPUTS,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(p.c_str()));
    if(!request->inputs.empty()) {
      auto output=kz::suggestedArchive(request->inputs);request->suggested=output.wstring();
      SetDlgItemTextW(dialog,IDC_OUTPUT,output.c_str());
    }
    RECT parent,rect;GetWindowRect(window,&parent);GetWindowRect(dialog,&rect);
    SetWindowPos(dialog,nullptr,parent.left+(parent.right-parent.left-(rect.right-rect.left))/2,parent.top+(parent.bottom-parent.top-(rect.bottom-rect.top))/2,0,0,SWP_NOSIZE|SWP_NOZORDER);
    updateDialog(dialog);return TRUE;
  }
  if(msg==WM_CLOSE){SetDlgItemTextW(dialog,IDC_PASSWORD,L"");EndDialog(dialog,IDCANCEL);return TRUE;}
  if(msg!=WM_COMMAND || !request)return FALSE;
  int id=LOWORD(wp);
  try {
    if(id==IDCANCEL){SetDlgItemTextW(dialog,IDC_PASSWORD,L"");EndDialog(dialog,IDCANCEL);return TRUE;}
    if((id==IDC_FORMAT||id==IDC_SPLIT)&&HIWORD(wp)==CBN_SELCHANGE) {
      if(id==IDC_FORMAT) {
        auto output=kz::fs::path(text(GetDlgItem(dialog,IDC_OUTPUT)));
        int index=static_cast<int>(SendDlgItemMessageW(dialog,IDC_FORMAT,CB_GETCURSEL,0,0));
        if(!output.empty()){bool automatic=output.wstring()==request->suggested;output.replace_extension(kz::fs::u8path(std::string(".")+extensionForIndex(index)));SetDlgItemTextW(dialog,IDC_OUTPUT,output.c_str());if(automatic)request->suggested=output.wstring();}
      }
      updateDialog(dialog);return TRUE;
    }
    if(id==IDC_ADD_FILES||id==IDC_ADD_FOLDER) {
      auto files=choose(id==IDC_ADD_FOLDER,id==IDC_ADD_FILES,false,L"",dialog);
      for(const auto& p:files) {
        if(std::find(request->inputs.begin(),request->inputs.end(),p)!=request->inputs.end())continue;
        request->inputs.push_back(p);SendDlgItemMessageW(dialog,IDC_INPUTS,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(p.c_str()));
      }
      suggestOutput(dialog,*request);
      return TRUE;
    }
    if(id==IDC_CLEAR_INPUTS){request->inputs.clear();SendDlgItemMessageW(dialog,IDC_INPUTS,LB_RESETCONTENT,0,0);suggestOutput(dialog,*request);return TRUE;}
    if(id==IDC_BROWSE_OUTPUT) {
      int fmt=static_cast<int>(SendDlgItemMessageW(dialog,IDC_FORMAT,CB_GETCURSEL,0,0));
      auto output=text(GetDlgItem(dialog,IDC_OUTPUT));
      auto files=choose(false,false,true,output.empty()?kz::suggestedArchive(request->inputs,extensionForIndex(fmt)).filename().wstring():output,dialog);
      if(!files.empty())SetDlgItemTextW(dialog,IDC_OUTPUT,files[0].c_str());return TRUE;
    }
    if(id==IDOK) {
      int fmt=static_cast<int>(SendDlgItemMessageW(dialog,IDC_FORMAT,CB_GETCURSEL,0,0));
      kz::Options options;options.unicodeNames=preferences.unicodeNames;options.storeTimes=preferences.storeTimes;options.excludeThumbs=preferences.excludeThumbs;options.multiThread=preferences.parallel;options.format=formatForIndex(fmt);
      int levels[]={0,1,5,9};int level=static_cast<int>(SendDlgItemMessageW(dialog,IDC_LEVEL,CB_GETCURSEL,0,0));
      options.level=levels[std::clamp(level,0,3)];
      options.selfExtracting=fmt==7;
      if(fmt!=2&&!(fmt>=4&&fmt<=6)&&fmt<8) {
        options.password=kz::narrow(text(GetDlgItem(dialog,IDC_PASSWORD)));
        if(fmt==0||fmt==1)options.split=kz::splitArgument(static_cast<size_t>(SendDlgItemMessageW(dialog,IDC_SPLIT,CB_GETCURSEL,0,0)),kz::narrow(text(GetDlgItem(dialog,IDC_CUSTOM_SPLIT))));
        options.hideNames=(fmt==1||fmt==7)&&IsDlgButtonChecked(dialog,IDC_HIDE_NAMES)==BST_CHECKED;
      }
      auto path=text(GetDlgItem(dialog,IDC_OUTPUT));
      if(path.empty())throw std::runtime_error("저장할 파일 이름을 지정하세요.");
      request->output=kz::fs::absolute(kz::fs::path(path));
      if(!kz::fs::is_directory(request->output.parent_path()))throw std::runtime_error("저장할 상위 폴더가 존재하지 않습니다.");
      if(request->output.filename().empty())throw std::runtime_error("파일 이름이 필요합니다.");
      kz::createArgs(options,request->output,request->inputs);
      request->options=std::move(options);request->testAfter=IsDlgButtonChecked(dialog,IDC_TEST_AFTER)==BST_CHECKED;
      SetDlgItemTextW(dialog,IDC_PASSWORD,L"");EndDialog(dialog,IDOK);return TRUE;
    }
  }catch(const std::exception& e){SetDlgItemTextW(dialog,IDC_DIALOG_ERROR,kz::widen(e.what()).c_str());}
  return FALSE;
}
std::string normalized(std::string name) {
  std::replace(name.begin(),name.end(),'\\','/');
  while(!name.empty()&&name.back()=='/')name.pop_back();
  return name;
}
void rememberArchive(){
  if(archive.empty())return;
  recentFiles.erase(std::remove(recentFiles.begin(),recentFiles.end(),archive),recentFiles.end());recentFiles.insert(recentFiles.begin(),archive);if(recentFiles.size()>10)recentFiles.resize(10);
  HKEY key;if(RegCreateKeyExW(HKEY_CURRENT_USER,L"Software\\EoriniZip\\Recent",0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)==ERROR_SUCCESS){
    for(size_t i=0;i<10;++i){auto name=std::to_wstring(i);if(i<recentFiles.size()){auto value=recentFiles[i].wstring();RegSetValueExW(key,name.c_str(),0,REG_SZ,reinterpret_cast<const BYTE*>(value.c_str()),static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));}else RegDeleteValueW(key,name.c_str());}RegCloseKey(key);
  }
}
void displayFolder(const std::string& folder) {
  currentFolder=folder;std::map<std::string,kz::Entry> children;
  std::string prefix=folder.empty()?"":folder+"/";
  for(const auto& original:archiveEntries){
    auto name=normalized(original.name);if(name.size()<=prefix.size()||name.compare(0,prefix.size(),prefix)!=0)continue;
    auto tail=name.substr(prefix.size());auto slash=tail.find('/');
    auto childName=tail.substr(0,slash);auto fullName=prefix+childName;
    if(slash!=std::string::npos){if(!children.count(childName)){kz::Entry e;e.name=fullName;e.directory=true;children[childName]=e;}}
    else{auto e=original;e.name=fullName;children[childName]=e;}
  }
  visibleEntries.clear();
  for(bool directories:{true,false})for(const auto& pair:children)if(pair.second.directory==directories)visibleEntries.push_back(pair.second);
  std::stable_sort(visibleEntries.begin(),visibleEntries.end(),[](const auto& a,const auto& b){
    if(a.directory!=b.directory)return a.directory;
    int result=0;
    if(sortColumn==1)result=a.size<b.size?-1:a.size>b.size?1:0;
    else if(sortColumn==2)result=a.packed<b.packed?-1:a.packed>b.packed?1:0;
    else if(sortColumn==3)result=a.modified.compare(b.modified);
    else if(sortColumn==4)result=static_cast<int>(a.encrypted)-static_cast<int>(b.encrypted);
    if(!result)result=a.name.compare(b.name);return sortAscending?result<0:result>0;
  });
  SendMessageW(list,WM_SETREDRAW,FALSE,0);ListView_DeleteAllItems(list);
  for(size_t i=0;i<visibleEntries.size();++i){
    const auto& e=visibleEntries[i];auto name=e.name.substr(prefix.size());
    std::wstring values[]={kz::widen(kz::composeFilename(name)),e.directory?L"":std::to_wstring(e.size),e.directory?L"":std::to_wstring(e.packed),kz::widen(e.modified),e.encrypted?L"암호":L""};
    LVITEMW item{};item.mask=LVIF_TEXT;item.iImage=e.directory?folderIcon:fileIcon;if(item.iImage>=0)item.mask|=LVIF_IMAGE;
    item.iItem=static_cast<int>(i);item.pszText=values[0].data();ListView_InsertItem(list,&item);
    for(int j=1;j<5;++j)ListView_SetItemText(list,static_cast<int>(i),j,values[j].data());
  }
  SendMessageW(list,WM_SETREDRAW,TRUE,0);InvalidateRect(list,nullptr,TRUE);
}
void display(const std::vector<kz::Entry>& entries) {
  archiveEntries=entries;buildingTree=true;TreeView_DeleteAllItems(tree);treePaths.clear();treeItems.clear();
  auto insert=[&](const std::string& path,const std::wstring& label,HTREEITEM parent){
    TVINSERTSTRUCTW item{};item.hParent=parent;item.hInsertAfter=TVI_LAST;item.item.mask=TVIF_TEXT|TVIF_PARAM;
    item.item.pszText=const_cast<wchar_t*>(label.c_str());item.item.lParam=static_cast<LPARAM>(treePaths.size());treePaths.push_back(path);
    item.item.iImage=item.item.iSelectedImage=path.empty()?fileIcon:folderIcon;
    if(item.item.iImage>=0)item.item.mask|=TVIF_IMAGE|TVIF_SELECTEDIMAGE;
    auto handle=TreeView_InsertItem(tree,&item);treeItems[path]=handle;return handle;
  };
  auto root=insert("",archive.filename().wstring(),TVI_ROOT);
  std::map<std::string,bool> folders;
  for(const auto& e:entries){
    auto path=normalized(e.name);if(e.directory)folders[path]=true;
    size_t offset=0;while((offset=path.find('/',offset))!=std::string::npos){folders[path.substr(0,offset)]=true;++offset;}
  }
  for(const auto& folder:folders){
    auto slash=folder.first.rfind('/');auto parent=slash==std::string::npos?"":folder.first.substr(0,slash);
    auto label=slash==std::string::npos?folder.first:folder.first.substr(slash+1);
    insert(folder.first,kz::widen(kz::composeFilename(label)),treeItems.at(parent));
  }
  TreeView_Expand(tree,root,TVE_EXPAND);buildingTree=false;TreeView_SelectItem(tree,root);displayFolder("");
}
std::chrono::steady_clock::time_point jobStarted,phaseStarted;
int lastPhase=-1, lastProgress=-2;
bool progressMarquee=false;
std::wstring durationText(long long seconds) {
  return std::to_wstring(seconds/60)+L"분 "+std::to_wstring(seconds%60)+L"초";
}
INT_PTR CALLBACK progressProcedure(HWND dialog,UINT msg,WPARAM wp,LPARAM) {
  if(msg==WM_CTLCOLORDLG||msg==WM_CTLCOLORSTATIC){
    HDC hdc=(HDC)wp;SetBkMode(hdc,TRANSPARENT);return (INT_PTR)GetStockObject(WHITE_BRUSH);
  }
  if(msg==WM_INITDIALOG){kz::ui::dialog(dialog);
    lastProgress=-2;progressMarquee=false;
    SendDlgItemMessageW(dialog,IDC_PROGRESS_BAR,PBM_SETRANGE32,0,100);
    RECT owner{},rect{},work{};GetWindowRect(window,&owner);GetWindowRect(dialog,&rect);
    MONITORINFO monitor{sizeof(monitor)};GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor);work=monitor.rcWork;
    int width=rect.right-rect.left,height=rect.bottom-rect.top;
    int x=std::max(work.left,std::min(owner.left+(owner.right-owner.left-width)/2,work.right-width));
    int y=std::max(work.top,std::min(owner.top+(owner.bottom-owner.top-height)/2,work.bottom-height));
    SetWindowPos(dialog,nullptr,x,y,0,0,SWP_NOSIZE|SWP_NOZORDER);
    SetTimer(dialog,1,250,nullptr);return TRUE;
  }
  if(msg==WM_TIMER&&busy&&engine){
    const auto now=std::chrono::steady_clock::now();
    const int phase=engine->phase(),percent=engine->progress();
    if(phase!=lastPhase){lastPhase=phase;phaseStarted=now;}
    const wchar_t* label=phase==1?L"압축 중":phase==2?L"압축 해제 중":phase==3?L"검사 중":L"파일 확인 중";
    auto title=std::wstring(label)+(percent>=0?L" · "+std::to_wstring(percent)+L"%":L"...");

    HWND bar=GetDlgItem(dialog,IDC_PROGRESS_BAR);
    bool marquee=percent<0;
    if(marquee!=progressMarquee){
      auto style=GetWindowLongPtrW(bar,GWL_STYLE);
      if(!marquee)SendMessageW(bar,PBM_SETMARQUEE,FALSE,0);
      SetWindowLongPtrW(bar,GWL_STYLE,marquee?style|PBS_MARQUEE:style&~PBS_MARQUEE);
      if(marquee)SendMessageW(bar,PBM_SETMARQUEE,TRUE,40);
      progressMarquee=marquee;
    }
    if(percent>=0&&percent!=lastProgress){SendMessageW(bar,PBM_SETPOS,percent,0);lastProgress=percent;}
    auto elapsed=std::chrono::duration_cast<std::chrono::seconds>(now-jobStarted).count();
    auto stage=std::chrono::duration_cast<std::chrono::seconds>(now-phaseStarted).count();
    auto remaining=percent>0&&percent<100&&stage>=1?durationText(stage*(100-percent)/percent):percent==100?L"마무리 중":L"계산 중";
    title+=L" · 경과 "+durationText(elapsed);
    if(text(dialog)!=title)SetWindowTextW(dialog,title.c_str());
    auto info=std::wstring(label)+L" · 예상 남은 시간 "+remaining;
    if(!IsWindowEnabled(GetDlgItem(dialog,IDCANCEL)))info=L"취소 중 · 임시 파일을 정리하고 있습니다...";
    if(text(GetDlgItem(dialog,IDC_PROGRESS_STATUS))!=info)SetDlgItemTextW(dialog,IDC_PROGRESS_STATUS,info.c_str());return TRUE;
  }
  if(msg==WM_CLOSE||(msg==WM_COMMAND&&LOWORD(wp)==IDCANCEL)){
    if(busy){if(engine)engine->cancel();SetDlgItemTextW(dialog,IDC_PROGRESS_STATUS,L"취소 중...");EnableWindow(GetDlgItem(dialog,IDCANCEL),FALSE);}
    else{KillTimer(dialog,1);DestroyWindow(dialog);progressWindow=nullptr;EnableWindow(window,TRUE);SetActiveWindow(window);}
    return TRUE;
  }
  return FALSE;
}
void start(std::function<Result()> task,int kind=0,std::function<void(std::string)> retry={}) {
  if(busy)return;
  if(!engine)throw std::runtime_error("설정 → 압축 엔진 연결에서 공식 7z.exe를 선택하세요.");
  if(worker.joinable())worker.join();
  engine->configureRead(codePages[preferences.codePageIndex],preferences.parallel,preferences.zone);
  engine->configureTemporaryDirectory(temporaryFolder);
  passwordRetry=std::move(retry);jobKind=kind;busy=true;engine->resetCancel();for(auto c:controls)EnableWindow(c,FALSE);
  EnableWindow(GetDlgItem(window,Cancel+1000),TRUE);SetWindowTextW(statusText,L"작업 중…  도구 메뉴에서 취소할 수 있습니다.");
  jobStarted=phaseStarted=std::chrono::steady_clock::now();lastPhase=-1;
  progressWindow=CreateDialogParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_PROGRESS),window,progressProcedure,0);
  if(progressWindow){EnableWindow(window,FALSE);ShowWindow(progressWindow,SW_SHOW);}
  worker=std::thread([task=std::move(task)]{
    auto result=std::make_unique<Result>();
    try{*result=task();}catch(const kz::PasswordRequired& e){result->message=e.what();result->success=false;result->passwordNeeded=true;}catch(const std::exception& e){result->message=e.what();result->success=false;}
    PostMessageW(window,Finished,0,reinterpret_cast<LPARAM>(result.release()));
  });
}
// One retry path serves open, app extraction and Explorer extraction.
void archiveTask(const kz::fs::path& input,int mode,const kz::fs::path& destination={},const std::vector<std::string>& selected={},const std::string& secret="") {
  start([=]{
    auto rows=engine->list(input,secret);
    if(secret.empty()&&std::any_of(rows.begin(),rows.end(),[](const auto& e){return e.encrypted;}))throw kz::PasswordRequired("암호화된 압축 파일입니다.");
    if(mode==0){
      if(std::any_of(rows.begin(),rows.end(),[](const auto& e){return e.encrypted;}))engine->test(input,secret);
      return Result{std::move(rows),true,"목록 읽기 완료"};
    }
    if(mode==4){engine->test(input,secret);return Result{{},false,"압축 파일 검사 완료"};}
    const auto target=destination.empty()?kz::fs::absolute(input).parent_path():destination;
    auto output=(mode==2||mode==3)?engine->extractSmart(input,target,secret,mode==3):engine->extract(input,target,secret,selected);
    return Result{{},false,"해제 완료: "+output.u8string()};
  },mode==0?0:mode==4?3:2,[=](std::string next){
    SetWindowTextW(password,kz::widen(next).c_str());
    archiveTask(input,mode,destination,selected,next);
  });
}
void batchExtractTask(const std::vector<kz::fs::path>& inputs,std::map<std::wstring,std::string> secrets={}) {
  auto needed=std::make_shared<kz::fs::path>();
  start([inputs,secrets,needed]{
    // Validate passwords for every archive before publishing any batch output.
    for(const auto& input:inputs){
      *needed=input;auto it=secrets.find(input.wstring());auto secret=it==secrets.end()?std::string{}:it->second;
      auto entries=engine->list(input,secret);
      if(std::any_of(entries.begin(),entries.end(),[](const auto& e){return e.encrypted;})){
        if(secret.empty())throw kz::PasswordRequired("암호화된 압축 파일: "+input.filename().u8string());
        engine->test(input,secret);
      }
    }
    size_t completed=0;
    for(const auto& input:inputs){auto it=secrets.find(input.wstring());auto secret=it==secrets.end()?std::string{}:it->second;
      try{engine->extractSmart(input,kz::fs::absolute(input).parent_path(),secret,true);++completed;}
      catch(const std::exception& e){throw std::runtime_error(std::to_string(completed)+"개 완료 후 중단: "+input.filename().u8string()+"\n"+e.what());}}
    return Result{{},false,std::to_string(completed)+"개 개별 해제 완료"};
  },2,[inputs,secrets,needed](std::string value)mutable{secrets[needed->wstring()]=std::move(value);batchExtractTask(inputs,std::move(secrets));});
}void reload() {
  if(archive.empty())return;showHome(false);
  archiveTask(archive,0,{}, {},kz::narrow(text(password)));
}void createArchive(std::vector<kz::fs::path> inputs={}) {
  CreateRequest request;request.inputs=std::move(inputs);
  if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_CREATE),window,createProcedure,reinterpret_cast<LPARAM>(&request))!=IDOK)return;
  start([request=std::move(request)] {
    auto destination=engine->create(request.options,request.output,request.inputs);
    if(request.testAfter) {
      auto output=destination;

      engine->test(output,request.options.password);
    }
    return Result{{},false,"압축 완료"+std::string(request.testAfter?" · 검사 통과: ":": ")+destination.u8string()};
  },1);
}
void copyNames() {
  std::wstring names;int row=-1;
  while((row=ListView_GetNextItem(list,row,LVNI_SELECTED))!=-1){
    names+=kz::widen(visibleEntries.at(static_cast<size_t>(row)).name);names+=L"\r\n";
  }
  if(names.empty()||!OpenClipboard(window))return;
  auto memory=GlobalAlloc(GMEM_MOVEABLE,(names.size()+1)*sizeof(wchar_t));
  if(memory){auto p=GlobalLock(memory);if(p){memcpy(p,names.c_str(),(names.size()+1)*sizeof(wchar_t));GlobalUnlock(memory);EmptyClipboard();if(!SetClipboardData(CF_UNICODETEXT,memory))GlobalFree(memory);}else GlobalFree(memory);}
  CloseClipboard();
}
INT_PTR CALLBACK findProcedure(HWND dialog,UINT msg,WPARAM wp,LPARAM) {
  if(msg==WM_INITDIALOG){kz::ui::dialog(dialog);return TRUE;}
  if(msg==WM_CLOSE){EndDialog(dialog,IDCANCEL);return TRUE;}
  if(msg!=WM_COMMAND)return FALSE;
  if(LOWORD(wp)==IDCANCEL){EndDialog(dialog,IDCANCEL);return TRUE;}
  if(LOWORD(wp)==IDOK) {
    const auto query=text(GetDlgItem(dialog,IDC_FIND_TEXT));if(query.empty())return TRUE;
    const size_t count=archiveEntries.size();
    auto cursor=static_cast<size_t>(GetWindowLongPtrW(dialog,DWLP_USER));
    for(size_t n=0;n<count;++n){
      const size_t index=(cursor+n)%count;
      auto name=kz::widen(archiveEntries[index].name);
      if(FindNLSStringEx(LOCALE_NAME_INVARIANT,FIND_FROMSTART|NORM_IGNORECASE,name.c_str(),static_cast<int>(name.size()),query.c_str(),static_cast<int>(query.size()),nullptr,nullptr,nullptr,0)<0)continue;
      const auto path=normalized(archiveEntries[index].name);
      const auto slash=path.rfind('/');
      const auto parent=slash==std::string::npos?std::string{}:path.substr(0,slash);
      showHome(false);
      auto found=treeItems.find(parent);
      if(found!=treeItems.end()){TreeView_SelectItem(tree,found->second);TreeView_EnsureVisible(tree,found->second);}
      displayFolder(parent);
      ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
      for(size_t row=0;row<visibleEntries.size();++row)if(normalized(visibleEntries[row].name)==path){
        ListView_SetItemState(list,static_cast<int>(row),LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        ListView_EnsureVisible(list,static_cast<int>(row),FALSE);break;
      }
      SetWindowLongPtrW(dialog,DWLP_USER,static_cast<LONG_PTR>((index+1)%count));
      SetDlgItemTextW(dialog,IDC_FIND_RESULT,name.c_str());return TRUE;
    }
    SetDlgItemTextW(dialog,IDC_FIND_RESULT,L"일치하는 파일이 없습니다.");return TRUE;
  }
  return FALSE;
}
void settingsPage(HWND dialog) {
  int page=static_cast<int>(SendDlgItemMessageW(dialog,IDC_CATEGORIES,LB_GETCURSEL,0,0));
  const wchar_t* titles[]={L"일반 설정",L"파일 연결",L"탐색기 메뉴",L"압축 풀기",L"압축하기",L"보기/편집",L"보안 설정",L"고급 설정",L"언어 설정"};
  SetDlgItemTextW(dialog,IDC_SETTINGS_TITLE,titles[std::clamp(page,0,8)]);
  for(int id:{IDC_PREF_ESCAPE,IDC_PREF_GRID,IDC_PREF_FULLROW,IDC_PREF_HOME})ShowWindow(GetDlgItem(dialog,id),page==0?SW_SHOW:SW_HIDE);
  for(int id:{IDC_PREF_TEST,IDC_PREF_LEVEL,IDC_PREF_UNICODE,IDC_PREF_TIMES,IDC_PREF_THUMBS,IDC_PREF_CLOSE_CREATE})ShowWindow(GetDlgItem(dialog,id),page==4?SW_SHOW:SW_HIDE);
  for(int id:{IDC_ASSOC_LIST,IDC_ASSOC_APPLY,IDC_DEFAULT_APPS,IDC_ASSOC_ALL,IDC_ASSOC_NONE})ShowWindow(GetDlgItem(dialog,id),page==1?SW_SHOW:SW_HIDE);
  for(int id:{IDC_SHELL_INSTALL,IDC_SHELL_REMOVE})ShowWindow(GetDlgItem(dialog,id),page==2?SW_SHOW:SW_HIDE);
  for(int id:{IDC_PREF_TREE,IDC_PREF_STATUS,IDC_PREF_COLOR,IDC_PREF_FONT,IDC_PREF_FONT_SIZE,IDC_PREF_COLUMNS})ShowWindow(GetDlgItem(dialog,id),page==5?SW_SHOW:SW_HIDE);
  for(int id:{IDC_PREF_PARALLEL,IDC_PREF_CODEPAGE,IDC_PREF_CLOSE_EXTRACT})ShowWindow(GetDlgItem(dialog,id),page==3?SW_SHOW:SW_HIDE);
  ShowWindow(GetDlgItem(dialog,IDC_PREF_ZONE),page==6?SW_SHOW:SW_HIDE);
  for(int id:{IDC_PREF_EXPORT,IDC_PREF_IMPORT,IDC_PREF_TEMP,IDC_PREF_TEMP_RESET,IDC_PREF_UPDATE})ShowWindow(GetDlgItem(dialog,id),page==7?SW_SHOW:SW_HIDE);
  ShowWindow(GetDlgItem(dialog,IDC_PREF_LANGUAGE),page==8?SW_SHOW:SW_HIDE);
  const wchar_t* notes[]={
    L"설정은 현재 Windows 사용자에게 저장됩니다. 확인을 누르면 즉시 적용됩니다.",
    L"확장자를 선택하고 연결 프로그램 등록을 누르면 즉시 적용됩니다. 기본 앱 변경은 Windows 기본 앱 설정에서 선택하세요.",
    L"클래식 메뉴 등록/제거는 즉시 적용됩니다. Windows 11 첫 메뉴는 설치 프로그램에서 서명 패키지를 등록합니다. 어린이zip 하위 메뉴에서 압축/해제 명령을 사용할 수 있습니다.",
    L"선택한 폴더에 압축 내용을 직접 해제합니다. 같은 이름은 덮어쓰지 않습니다.\n\nZIP 코드페이지는 기존 ZIP의 파일명 해석에 적용됩니다. UTF-8 표시가 있는 파일은 원래 인코딩을 사용합니다. 멀티코어 활용 범위는 압축 방식에 따라 다릅니다.",
    L"선택한 압축 방법과 검사 옵션이 새 압축 창의 기본값으로 적용됩니다.",
    L"폴더 트리, 상태 표시줄, 테마, 파일 목록 글꼴과 크기를 설정합니다. 칼럼 버튼에서 크기/날짜/암호 열 표시를 선택합니다. 이미지·텍스트는 보기 메뉴에서 미리볼 수 있습니다.",
    L"해제 전 경로 탈출, 링크, 정규화 후 중복 경로를 검사합니다. 다운로드 출처를 보존할 수 있습니다. 파일 메뉴의 Microsoft Defender 검사와 현재 사용자 자격 증명 관리자를 통한 명시적 암호 저장을 지원합니다.",
    L"최대 100,000개 항목을 지원합니다. 압축을 풀기 전에 대상 드라이브의 여유 공간을 확인합니다. 환경설정 INI에는 암호를 포함하지 않습니다. 임시 폴더 경로는 이 PC에만 저장합니다. 해제 결과는 대상 폴더에서 검증 후 이동합니다.",
    L"한국어 / English\n\n메뉴와 기본 대화상자 언어는 다음 실행부터 적용됩니다. 일부 엔진 오류와 상세 안내는 한국어로 표시될 수 있습니다."
  };
  const wchar_t* englishNotes[]={
    L"Preferences are stored for the current Windows user and applied when you choose OK.",
    L"Register the selected extensions, then choose default apps in Windows Settings.",
    L"Classic menu registration applies immediately. The installer registers the Windows 11 identity package. Compression and extraction commands appear under EoriniZip.",
    L"Extract directly to the chosen folder. Existing names get a number. ZIP code pages apply to legacy names; UTF-8 names retain their encoding. macOS decomposed names are composed when extracted.",
    L"The selected level and test option are defaults for new archives. GZIP/BZIP2/XZ take one file. ISO takes one folder. WIM is stored without compression.",
    L"Choose the folder tree, status bar, theme, list font and size. The columns button selects size, date and encryption columns. Preview images and text from the View menu.",
    L"Extraction checks paths, links and Unicode name collisions. Origin information can be preserved. Use File > Microsoft Defender scan and Settings > Save password for explicit current-user credential storage.",
    L"Up to 100,000 entries. Available space on the destination drive is checked before extraction. INI export excludes passwords. Temporary folder paths are stored only on this PC. Auto-update checks GitHub Releases on startup and exit with SHA-256 verification.",
    L"Korean / English. Menu and basic dialog labels change after restarting. Some detailed messages and engine errors can remain Korean."
  };
  SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,(kz::ui::english?englishNotes:notes)[std::clamp(page,0,8)]);
}
void fillSettings(HWND dialog,const PreferencesData& p) {
  pendingTheme=p.theme;
  SendDlgItemMessageW(dialog,IDC_PREF_LANGUAGE,CB_SETCURSEL,p.language,0);
  CheckDlgButton(dialog,IDC_PREF_UPDATE,p.checkUpdates?BST_CHECKED:BST_UNCHECKED);
  SendDlgItemMessageW(dialog,IDC_PREF_FONT,CB_SETCURSEL,p.fontFamily,0);SendDlgItemMessageW(dialog,IDC_PREF_FONT_SIZE,CB_SETCURSEL,p.fontSize,0);
  SetWindowLongPtrW(GetDlgItem(dialog,IDC_PREF_COLUMNS),GWLP_USERDATA,p.columnMask);
  CheckDlgButton(dialog,IDC_PREF_CLOSE_CREATE,p.closeAfterCreate?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_CLOSE_EXTRACT,p.closeAfterExtract?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_UNICODE,p.unicodeNames?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_TIMES,p.storeTimes?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_THUMBS,p.excludeThumbs?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_PARALLEL,p.parallel?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_ZONE,p.zone?BST_CHECKED:BST_UNCHECKED);
  SendDlgItemMessageW(dialog,IDC_PREF_CODEPAGE,CB_SETCURSEL,p.codePageIndex,0);
  CheckDlgButton(dialog,IDC_PREF_TREE,p.showTree?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_STATUS,p.showStatus?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_ESCAPE,p.escape?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_GRID,p.grid?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_FULLROW,p.fullRow?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_HOME,p.startHome?BST_CHECKED:BST_UNCHECKED);
  CheckDlgButton(dialog,IDC_PREF_TEST,p.test?BST_CHECKED:BST_UNCHECKED);
  SendDlgItemMessageW(dialog,IDC_PREF_LEVEL,CB_SETCURSEL,p.level,0);
}
INT_PTR CALLBACK settingsProcedure(HWND dialog,UINT msg,WPARAM wp,LPARAM lp) {
  if(msg==WM_INITDIALOG){kz::ui::dialog(dialog);
    SendDlgItemMessageW(dialog,IDC_PREF_LANGUAGE,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"한국어"));SendDlgItemMessageW(dialog,IDC_PREF_LANGUAGE,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"English"));
    pendingTemporaryFolder=temporaryFolder;
    for(auto family:{L"Segoe UI",L"맑은 고딕",L"굴림"})SendDlgItemMessageW(dialog,IDC_PREF_FONT,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(family));
    for(auto size:{L"글꼴 크기: 12",L"글꼴 크기: 14",L"글꼴 크기: 16",L"글꼴 크기: 18",L"글꼴 크기: 20"})SendDlgItemMessageW(dialog,IDC_PREF_FONT_SIZE,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(size));
    for(auto title:{L"일반 설정",L"파일 연결",L"탐색기 메뉴",L"압축 풀기",L"압축하기",L"보기/편집",L"보안 설정",L"고급 설정",L"언어 설정"})
      SendDlgItemMessageW(dialog,IDC_CATEGORIES,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(title));
    for(auto title:{L"압축하지 않음",L"빠르게",L"보통",L"최대로"})
      SendDlgItemMessageW(dialog,IDC_PREF_LEVEL,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(title));
    for(auto label:{L"ZIP 코드페이지: 자동",L"한국어 (949)",L"일본어 (932)",L"중국어 간체 (936)",L"중국어 번체 (950)",L"서유럽어 (1252)",L"UTF-8 (65001)"})
      SendDlgItemMessageW(dialog,IDC_PREF_CODEPAGE,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
    for(size_t i=0;i<kz::win::extensions().size();++i){
      const auto& ext=kz::win::extensions()[i];
      SendDlgItemMessageW(dialog,IDC_ASSOC_LIST,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(ext.c_str()));
      SendDlgItemMessageW(dialog,IDC_ASSOC_LIST,LB_SETSEL,kz::win::associated(ext),i);
    }
    SendDlgItemMessageW(dialog,IDC_CATEGORIES,LB_SETCURSEL,std::clamp(static_cast<int>(lp),0,8),0);fillSettings(dialog,preferences);settingsPage(dialog);return TRUE;
  }
  if(msg==WM_CTLCOLORLISTBOX&&reinterpret_cast<HWND>(wp)){
    SetBkColor(reinterpret_cast<HDC>(wp),RGB(255,225,122));SetTextColor(reinterpret_cast<HDC>(wp),RGB(65,48,12));
    SetDCBrushColor(reinterpret_cast<HDC>(wp),RGB(255,225,122));return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
  }
  if(msg==WM_CLOSE){EndDialog(dialog,IDCANCEL);return TRUE;}
  if(msg!=WM_COMMAND)return FALSE;
  if(LOWORD(wp)==IDC_CATEGORIES&&HIWORD(wp)==LBN_SELCHANGE){settingsPage(dialog);return TRUE;}
  if(LOWORD(wp)==IDC_ASSOC_ALL||LOWORD(wp)==IDC_ASSOC_NONE){
    SendDlgItemMessageW(dialog,IDC_ASSOC_LIST,LB_SETSEL,LOWORD(wp)==IDC_ASSOC_ALL,static_cast<LPARAM>(-1));
    return TRUE;
  }
  if(LOWORD(wp)==IDC_ASSOC_APPLY){
    try{
      std::vector<bool> selected;for(size_t i=0;i<kz::win::extensions().size();++i)selected.push_back(SendDlgItemMessageW(dialog,IDC_ASSOC_LIST,LB_GETSEL,i,0)>0);
      kz::win::associations(selected);SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,L"연결 프로그램 목록에 등록했습니다. 기본 앱 변경은 Windows 설정에서 선택하세요.");
    }catch(const std::exception& e){SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,kz::widen(e.what()).c_str());}return TRUE;
  }
  if(LOWORD(wp)==IDC_DEFAULT_APPS){ShellExecuteW(dialog,L"open",L"ms-settings:defaultapps",nullptr,nullptr,SW_SHOWNORMAL);return TRUE;}
  if(LOWORD(wp)==IDC_SHELL_INSTALL||LOWORD(wp)==IDC_SHELL_REMOVE){
    try{kz::win::shellRegistration(LOWORD(wp)==IDC_SHELL_INSTALL);SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,L"탐색기 메뉴 설정을 적용했습니다. 새 우클릭 메뉴부터 적용됩니다.");}
    catch(const std::exception& e){SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,kz::widen(e.what()).c_str());}return TRUE;
  }
  if(LOWORD(wp)==IDC_PREF_COLOR){
    static COLORREF custom[16]{};CHOOSECOLORW choice{sizeof(choice)};choice.hwndOwner=dialog;choice.rgbResult=pendingTheme;choice.lpCustColors=custom;choice.Flags=CC_FULLOPEN|CC_RGBINIT;
    if(ChooseColorW(&choice))pendingTheme=choice.rgbResult;return TRUE;
  }
  if(LOWORD(wp)==IDC_PREF_TEMP||LOWORD(wp)==IDC_PREF_TEMP_RESET){
    if(LOWORD(wp)==IDC_PREF_TEMP_RESET)pendingTemporaryFolder.clear();else{auto folders=choose(true,false,false,L"",dialog);if(folders.empty())return TRUE;pendingTemporaryFolder=folders[0];}
    SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,(L"확인을 누르면 임시 폴더 설정을 저장합니다: "+(pendingTemporaryFolder.empty()?std::wstring(L"OS 기본 임시 폴더"):pendingTemporaryFolder.wstring())).c_str());return TRUE;
  }
  if(LOWORD(wp)==IDC_PREF_COLUMNS){
    HMENU menu=CreatePopupMenu();const wchar_t* labels[]={L"원본 크기",L"압축 크기",L"수정 날짜",L"암호"};int mask=static_cast<int>(GetWindowLongPtrW(GetDlgItem(dialog,IDC_PREF_COLUMNS),GWLP_USERDATA));
    for(int i=0;i<4;++i)AppendMenuW(menu,MF_STRING|((mask&(1<<i))?MF_CHECKED:0),i+1,labels[i]);POINT point;GetCursorPos(&point);auto selected=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,point.x,point.y,0,dialog,nullptr);DestroyMenu(menu);
    if(selected>=1&&selected<=4)SetWindowLongPtrW(GetDlgItem(dialog,IDC_PREF_COLUMNS),GWLP_USERDATA,mask^(1<<(selected-1)));return TRUE;
  }
  if(LOWORD(wp)==IDC_PREF_EXPORT){
    try{
      auto paths=choose(false,false,true,L"EoriniZip-settings.ini",dialog);if(paths.empty())return TRUE;
      std::ofstream output(paths[0],std::ios::binary);
      output<<kz::exportPreferences(preferences);
      output.close();
      if(!output)throw std::runtime_error("설정 파일을 저장할 수 없습니다.");
      SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,L"현재 저장된 환경설정을 내보냈습니다.");
    }catch(const std::exception& e){SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,kz::widen(e.what()).c_str());}return TRUE;
  }
  if(LOWORD(wp)==IDC_PREF_IMPORT){
    try{
      auto paths=choose(false,false,false,L"",dialog);if(paths.empty())return TRUE;
      std::ifstream input(paths[0],std::ios::binary);
      if(!input)throw std::runtime_error("설정 파일을 읽을 수 없습니다.");
      std::string contents(65537,'\0');input.read(contents.data(),static_cast<std::streamsize>(contents.size()));
      if(input.bad())throw std::runtime_error("설정 파일 읽기에 실패했습니다.");
      contents.resize(static_cast<size_t>(input.gcount()));
      auto imported=kz::importPreferences(contents);
      fillSettings(dialog,imported);
      SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,L"설정을 가져왔습니다. 확인을 누르면 저장되고, 취소하면 기존 설정을 유지합니다.");
    }catch(const std::exception& e){SetDlgItemTextW(dialog,IDC_SETTINGS_NOTE,kz::widen(e.what()).c_str());}return TRUE;
  }
  if(LOWORD(wp)==IDC_PREF_RESET){fillSettings(dialog,PreferencesData{});pendingTemporaryFolder.clear();return TRUE;}
  if(LOWORD(wp)==IDCANCEL){EndDialog(dialog,IDCANCEL);return TRUE;}
  if(LOWORD(wp)==IDOK){
    auto previous=preferences;
    preferences.closeAfterCreate=IsDlgButtonChecked(dialog,IDC_PREF_CLOSE_CREATE)==BST_CHECKED;
    preferences.closeAfterExtract=IsDlgButtonChecked(dialog,IDC_PREF_CLOSE_EXTRACT)==BST_CHECKED;
    preferences.unicodeNames=IsDlgButtonChecked(dialog,IDC_PREF_UNICODE)==BST_CHECKED;
    preferences.storeTimes=IsDlgButtonChecked(dialog,IDC_PREF_TIMES)==BST_CHECKED;
    preferences.excludeThumbs=IsDlgButtonChecked(dialog,IDC_PREF_THUMBS)==BST_CHECKED;
    preferences.parallel=IsDlgButtonChecked(dialog,IDC_PREF_PARALLEL)==BST_CHECKED;
    preferences.zone=IsDlgButtonChecked(dialog,IDC_PREF_ZONE)==BST_CHECKED;
    preferences.codePageIndex=std::clamp(static_cast<int>(SendDlgItemMessageW(dialog,IDC_PREF_CODEPAGE,CB_GETCURSEL,0,0)),0,6);preferences.showTree=IsDlgButtonChecked(dialog,IDC_PREF_TREE)==BST_CHECKED;preferences.showStatus=IsDlgButtonChecked(dialog,IDC_PREF_STATUS)==BST_CHECKED;preferences.theme=pendingTheme;
    preferences.escape=IsDlgButtonChecked(dialog,IDC_PREF_ESCAPE)==BST_CHECKED;
    preferences.grid=IsDlgButtonChecked(dialog,IDC_PREF_GRID)==BST_CHECKED;
    preferences.fullRow=IsDlgButtonChecked(dialog,IDC_PREF_FULLROW)==BST_CHECKED;
    preferences.startHome=IsDlgButtonChecked(dialog,IDC_PREF_HOME)==BST_CHECKED;
    preferences.test=IsDlgButtonChecked(dialog,IDC_PREF_TEST)==BST_CHECKED;
    preferences.level=static_cast<int>(SendDlgItemMessageW(dialog,IDC_PREF_LEVEL,CB_GETCURSEL,0,0));
    preferences.checkUpdates=IsDlgButtonChecked(dialog,IDC_PREF_UPDATE)==BST_CHECKED;
    preferences.language=std::clamp(static_cast<int>(SendDlgItemMessageW(dialog,IDC_PREF_LANGUAGE,CB_GETCURSEL,0,0)),0,1);
    preferences.fontFamily=std::clamp(static_cast<int>(SendDlgItemMessageW(dialog,IDC_PREF_FONT,CB_GETCURSEL,0,0)),0,2);preferences.fontSize=std::clamp(static_cast<int>(SendDlgItemMessageW(dialog,IDC_PREF_FONT_SIZE,CB_GETCURSEL,0,0)),0,4);preferences.columnMask=static_cast<int>(GetWindowLongPtrW(GetDlgItem(dialog,IDC_PREF_COLUMNS),GWLP_USERDATA));
    if(!savePreferences()){preferences=previous;MessageBoxW(dialog,L"환경 설정을 저장할 수 없습니다.",L"어린이zip",MB_OK|MB_ICONERROR);return TRUE;}
    try{kz::win::registryString(preferencesKey,L"TemporaryFolder",pendingTemporaryFolder.wstring());temporaryFolder=pendingTemporaryFolder;}catch(const std::exception& e){MessageBoxW(dialog,kz::widen(e.what()).c_str(),L"어린이zip",MB_OK|MB_ICONERROR);return TRUE;}
    applyViewPreferences();
    if(preferences.language!=previous.language)MessageBoxW(dialog,L"언어 설정은 다음 실행부터 적용됩니다.",L"어린이zip",MB_OK|MB_ICONINFORMATION);
    ListView_SetExtendedListViewStyle(list,LVS_EX_DOUBLEBUFFER|(preferences.fullRow?LVS_EX_FULLROWSELECT:0)|(preferences.grid?LVS_EX_GRIDLINES:0));
    treeVisible=preferences.showTree;statusVisible=preferences.showStatus;ShowWindow(statusText,statusVisible?SW_SHOW:SW_HIDE);layout();InvalidateRect(window,nullptr,TRUE);
    EndDialog(dialog,IDOK);return TRUE;
  }
  return FALSE;
}
INT_PTR CALLBACK decryptProcedure(HWND dialog,UINT msg,WPARAM wp,LPARAM lp) {
  if(msg==WM_CTLCOLORDLG||msg==WM_CTLCOLORSTATIC){
    HDC hdc=(HDC)wp;SetBkMode(hdc,TRANSPARENT);return (INT_PTR)GetStockObject(WHITE_BRUSH);
  }
  if(msg==WM_INITDIALOG){kz::ui::dialog(dialog);SetWindowLongPtrW(dialog,DWLP_USER,lp);SendDlgItemMessageW(dialog,IDC_PASSWORD,EM_SETLIMITTEXT,4096,0);return TRUE;}
  if(msg==WM_CLOSE||(msg==WM_COMMAND&&LOWORD(wp)==IDCANCEL)){SetDlgItemTextW(dialog,IDC_PASSWORD,L"");EndDialog(dialog,IDCANCEL);return TRUE;}
  if(msg==WM_COMMAND&&LOWORD(wp)==IDOK){
    auto value=text(GetDlgItem(dialog,IDC_PASSWORD));if(value.empty())return TRUE;
    *reinterpret_cast<std::wstring*>(GetWindowLongPtrW(dialog,DWLP_USER))=std::move(value);
    SetDlgItemTextW(dialog,IDC_PASSWORD,L"");EndDialog(dialog,IDOK);return TRUE;
  }return FALSE;
}
bool askArchivePassword(std::wstring& secret) {
  return DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_DECRYPT),window,decryptProcedure,reinterpret_cast<LPARAM>(&secret))==IDOK;
}bool easyCryptFile(const kz::fs::path& file){auto ext=file.extension().wstring();return _wcsicmp(ext.c_str(),L".ezc")==0;}
bool fefFile(const kz::fs::path& file){auto ext=file.extension().wstring();return _wcsicmp(ext.c_str(),L".fef")==0||_wcsicmp(ext.c_str(),L".eee")==0;}
bool encryptedContainerFile(const kz::fs::path& file){return easyCryptFile(file)||fefFile(file);}
void decryptFile(const kz::fs::path& input) {
  std::wstring secret;
  if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_DECRYPT),window,decryptProcedure,reinterpret_cast<LPARAM>(&secret))!=IDOK)return;
  auto passwordValue=kz::narrow(secret);SecureZeroMemory(secret.data(),secret.size()*sizeof(wchar_t));secret.clear();
  if(fefFile(input)){
    start([input,passwordValue=std::move(passwordValue)]{return Result{{},false,"FEF(FocusOnCrypt) 복호화 및 무결성 검사 완료: "+engine->decryptFef(input,kz::fs::absolute(input).parent_path(),passwordValue).u8string()};},2);
  }else{
    start([input,passwordValue=std::move(passwordValue)]{return Result{{},false,"EasyCrypt 해제 및 무결성 검사 완료: "+engine->decryptEasyCrypt(input,kz::fs::absolute(input).parent_path(),passwordValue).u8string()};},2);
  }
}
INT_PTR CALLBACK renameProcedure(HWND dialog,UINT msg,WPARAM wp,LPARAM lp){
  if(msg==WM_INITDIALOG){kz::ui::dialog(dialog);SetWindowLongPtrW(dialog,DWLP_USER,lp);auto value=reinterpret_cast<std::wstring*>(lp);SetDlgItemTextW(dialog,IDC_RENAME_TEXT,value->c_str());SendDlgItemMessageW(dialog,IDC_RENAME_TEXT,EM_SETLIMITTEXT,255,0);return TRUE;}
  if(msg==WM_CLOSE||(msg==WM_COMMAND&&LOWORD(wp)==IDCANCEL)){EndDialog(dialog,IDCANCEL);return TRUE;}
  if(msg==WM_COMMAND&&LOWORD(wp)==IDOK){auto value=text(GetDlgItem(dialog,IDC_RENAME_TEXT));if(value.empty()||value.find_first_of(L"/\\")!=std::wstring::npos)return TRUE;*reinterpret_cast<std::wstring*>(GetWindowLongPtrW(dialog,DWLP_USER))=value;EndDialog(dialog,IDOK);return TRUE;}return FALSE;
}
void previewTask(const kz::fs::path& input,const std::string& name,const std::string& secret){
  start([=]{
    auto entries=engine->list(input,secret);auto found=std::find_if(entries.begin(),entries.end(),[&](const auto& e){return normalized(e.name)==normalized(name);});
    if(found==entries.end()||found->directory||found->size>32*1024*1024)throw std::runtime_error("미리보기 항목이 없거나 32 MiB 한도를 초과했습니다.");
    if(found->encrypted&&secret.empty())throw kz::PasswordRequired("미리보기에 암호가 필요합니다.");
    auto relative=kz::fs::u8path(kz::composeFilename(normalized(name)));if(!kz::win::imagePreview(relative)&&!kz::win::textPreview(relative))throw std::runtime_error("이미지(PNG/JPG/BMP/GIF)와 텍스트 파일만 미리보기할 수 있습니다.");
    kz::fs::path root;for(int n=0;n<100;++n){auto candidate=engine->temporaryDirectory()/("eorinizip-preview-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())+"-"+std::to_string(n));if(kz::fs::create_directory(candidate)){root=candidate;break;}}
    if(root.empty())throw std::runtime_error("미리보기 임시 폴더를 만들 수 없습니다.");
    try{engine->extract(input,root,secret,{name});Result result;result.message="미리보기 준비 완료";result.previewRoot=root;result.previewFile=root/relative;return result;}
    catch(...){std::error_code ec;kz::fs::remove_all(root,ec);throw;}
  },0,[=](std::string next){SetWindowTextW(password,kz::widen(next).c_str());previewTask(input,name,next);});
}
void editTask(const kz::fs::path& input,const std::string& action,const std::vector<std::string>& names,const std::string& secret){
  start([=]{engine->edit(input,action,names,secret);return Result{engine->list(input,secret),true,"압축 파일 수정 및 검사 완료"};},1,[=](std::string next){SetWindowTextW(password,kz::widen(next).c_str());editTask(input,action,names,next);});
}
INT_PTR CALLBACK commentProcedure(HWND dialog,UINT message,WPARAM wp,LPARAM lp){
  if(message==WM_INITDIALOG){kz::ui::dialog(dialog);SetWindowLongPtrW(dialog,DWLP_USER,lp);SetDlgItemTextW(dialog,IDC_COMMENT_TEXT,reinterpret_cast<std::wstring*>(lp)->c_str());SendDlgItemMessageW(dialog,IDC_COMMENT_TEXT,EM_SETLIMITTEXT,65535,0);return TRUE;}
  if(message==WM_CLOSE||(message==WM_COMMAND&&LOWORD(wp)==IDCANCEL)){EndDialog(dialog,IDCANCEL);return TRUE;}
  if(message==WM_COMMAND&&LOWORD(wp)==IDOK){*reinterpret_cast<std::wstring*>(GetWindowLongPtrW(dialog,DWLP_USER))=text(GetDlgItem(dialog,IDC_COMMENT_TEXT));EndDialog(dialog,IDOK);return TRUE;}return FALSE;
}
void commentTask(const kz::fs::path& input,const std::string& value,const std::string& secret){
  start([=]{engine->setComment(input,value,secret);return Result{{},false,"ZIP 설명 저장 및 무결성 검사 완료"};},1,[=](std::string next){SetWindowTextW(password,kz::widen(next).c_str());commentTask(input,value,next);});
}
kz::fs::path taskFolder(){
  for(int n=0;n<100;++n){auto path=engine->temporaryDirectory()/("eorinizip-transfer-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())+"-"+std::to_string(n));if(kz::fs::create_directory(path))return path;}
  throw std::runtime_error("임시 폴더를 만들 수 없습니다.");
}
void transferTask(const kz::fs::path& input,const std::vector<std::string>& names,const std::string& secret,bool edit){
  start([=]{
    const auto size=kz::fs::file_size(input);const auto stamp=kz::fs::last_write_time(input);
    auto entries=engine->list(input,secret);
    if(edit){auto found=std::find_if(entries.begin(),entries.end(),[&](const auto& e){return normalized(e.name)==normalized(names[0]);});
      if(found==entries.end()||found->directory||found->size>32*1024*1024||!kz::win::textPreview(kz::fs::u8path(found->name)))throw std::runtime_error("외부 편집은 32 MiB 이하 텍스트 파일 하나를 선택하세요.");}
    auto root=taskFolder();
    try{
      engine->extract(input,root,secret,names);Result result;result.message="클립보드에 파일 복사 완료 (프로그램을 열어 둔 상태에서 붙여넣으세요)";
      if(edit){result.editFile=root/kz::fs::u8path(kz::composeFilename(normalized(names[0])));result.editRoot=root;result.editName=names[0];result.editArchive=input;result.editPassword=secret;result.editSize=size;result.editStamp=stamp;}
      else result.clipboardRoot=root;
      return result;
    }catch(...){std::error_code ec;kz::fs::remove_all(root,ec);throw;}
  },0,[=](std::string next){SetWindowTextW(password,kz::widen(next).c_str());transferTask(input,names,next,edit);});
}
enum class UpdateTrigger { Startup, Exit, Manual };
struct UpdateCheckPayload {
  UpdateTrigger trigger = UpdateTrigger::Startup;
  kz::win::updater::CheckOutcome outcome;
};
struct UpdateDownloadResult {
  bool success = false;
  bool cancelled = false;
  bool relaunch = true;
  bool isPortable = false;
  bool closeAfter = false;
  kz::fs::path downloadedPath;
  std::string errorMessage;
  std::string releaseUrl;
};

std::thread updateCheckThread, updateDownloadThread;
std::atomic<bool> updateCheckRunning{false};
std::atomic<bool> updateDownloadRunning{false};
std::atomic<bool> updateCancelRequested{false};
bool checkingExitUpdate = false;
bool allowDirectClose = false;
HWND updateProgressWindow = nullptr;
std::string cachedReleaseEtag;
std::optional<kz::updater::ReleaseInfo> cachedReleaseInfo;
std::optional<kz::win::updater::CheckOutcome> pendingStartupOutcome;
std::mutex updateProgressMutex;
kz::win::updater::DownloadProgress latestUpdateProgress{};
std::wstring activeUpdateVersionLabel;

INT_PTR CALLBACK updateProgressProcedure(HWND dialog, UINT msg, WPARAM wp, LPARAM) {
  if (msg == WM_CTLCOLORDLG || msg == WM_CTLCOLORSTATIC) {
    HDC hdc = reinterpret_cast<HDC>(wp);
    SetBkMode(hdc, TRANSPARENT);
    return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
  }
  if (msg == WM_INITDIALOG) {
    kz::ui::dialog(dialog);
    SendDlgItemMessageW(dialog, IDC_UPDATE_BAR, PBM_SETRANGE32, 0, 1000);
    SendDlgItemMessageW(dialog, IDC_UPDATE_BAR, PBM_SETPOS, 0, 0);
    if (!activeUpdateVersionLabel.empty()) {
      std::wstring caption = kz::ui::english
          ? (L"EoriniZip " + activeUpdateVersionLabel + L" Auto Update")
          : (L"어린이zip " + activeUpdateVersionLabel + L" 자동 업데이트");
      SetWindowTextW(dialog, caption.c_str());
    }
    RECT owner{}, rect{}, work{};
    GetWindowRect(window, &owner);
    GetWindowRect(dialog, &rect);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
    work = monitor.rcWork;
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    int x = std::max(work.left, std::min(owner.left + (owner.right - owner.left - width) / 2, work.right - width));
    int y = std::max(work.top, std::min(owner.top + (owner.bottom - owner.top - height) / 2, work.bottom - height));
    SetWindowPos(dialog, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    return TRUE;
  }
  if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
    if (updateDownloadRunning.load()) {
      updateCancelRequested.store(true);
      SetDlgItemTextW(dialog, IDC_UPDATE_STATUS,
                      kz::ui::english ? L"Cancelling download..." : L"다운로드를 취소하는 중...");
      EnableWindow(GetDlgItem(dialog, IDCANCEL), FALSE);
    } else {
      DestroyWindow(dialog);
      updateProgressWindow = nullptr;
      EnableWindow(window, TRUE);
    }
    return TRUE;
  }
  return FALSE;
}

void startUpdateDownload(const kz::win::updater::CheckOutcome& outcome, bool relaunch, bool closeAfter) {
  if (!outcome.release.has_value() || !outcome.asset.has_value()) return;
  if (updateDownloadRunning.load()) {
    if (updateProgressWindow && IsWindow(updateProgressWindow)) SetForegroundWindow(updateProgressWindow);
    return;
  }
  if (updateDownloadThread.joinable()) updateDownloadThread.join();

  updateDownloadRunning.store(true);
  updateCancelRequested.store(false);
  {
    std::lock_guard<std::mutex> lock(updateProgressMutex);
    latestUpdateProgress = {};
  }

  const auto release = *outcome.release;
  const auto asset = *outcome.asset;
  const auto checksumsAsset = outcome.checksumsAsset;
  const bool isPortable = outcome.isPortable;
  const auto exePath = kz::fs::path(kz::win::executablePath());
  activeUpdateVersionLabel = L"v" + kz::widen(release.version);

  updateProgressWindow = CreateDialogParamW(
      GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_UPDATE_PROGRESS), window, updateProgressProcedure, 0);
  if (updateProgressWindow) {
    EnableWindow(window, FALSE);
    ShowWindow(updateProgressWindow, SW_SHOW);
  }

  updateDownloadThread = std::thread([release, asset, checksumsAsset, isPortable, exePath, relaunch, closeAfter] {
    auto res = std::make_unique<UpdateDownloadResult>();
    res->relaunch = relaunch;
    res->isPortable = isPortable;
    res->closeAfter = closeAfter;
    res->releaseUrl = release.htmlUrl.empty()
        ? ("https://github.com/" + std::string(kz::updater::kGithubOwner) + "/" +
           std::string(kz::updater::kGithubRepo) + "/releases/latest")
        : release.htmlUrl;
    try {
      const auto destPath = kz::fs::temp_directory_path() / L"EoriniZip-updates" / kz::widen(asset.name);
      res->downloadedPath = kz::win::updater::downloadReleaseAsset(
          asset,
          checksumsAsset,
          destPath,
          exePath,
          updateCancelRequested,
          [](const kz::win::updater::DownloadProgress& p) {
            {
              std::lock_guard<std::mutex> lock(updateProgressMutex);
              latestUpdateProgress = p;
            }
            if (window && IsWindow(window)) {
              PostMessageW(window, UpdateProgressMsg, 0, 0);
            }
          },
          8);
      res->success = true;
    } catch (const kz::win::updater::UpdateCancelled&) {
      res->cancelled = true;
    } catch (const std::exception& e) {
      res->errorMessage = e.what();
    }
    if (window && IsWindow(window)) {
      PostMessageW(window, UpdateDownloadDone, 0, reinterpret_cast<LPARAM>(res.release()));
    }
  });
}

bool confirmAndStartUpdate(const kz::win::updater::CheckOutcome& outcome, UpdateTrigger trigger) {
  if (!outcome.updateAvailable || !outcome.release.has_value() || !outcome.asset.has_value()) return false;
  const auto& rel = *outcome.release;
  const auto& asset = *outcome.asset;
  const std::string sizeStr = asset.size > 0 ? (" (" + kz::updater::formatBytes(asset.size) + ")") : "";
  const std::string notes = kz::updater::formatReleaseNotesPreview(rel.body);

  std::wstring msg;
  if (kz::ui::english) {
    msg = (trigger == UpdateTrigger::Exit)
        ? (L"A new version of EoriniZip (v" + kz::widen(rel.version) + L") is available.\nUpdate automatically before exiting?")
        : (L"A new version of EoriniZip (v" + kz::widen(rel.version) + L") is available.\nUpdate automatically now?");
    msg += L"\n\nCurrent: v" + kz::widen(outcome.currentVersion) + L"  →  Latest: v" + kz::widen(rel.version);
    msg += L"\nPackage: " + kz::widen(asset.name + sizeStr);
    msg += L"\n\nClick OK to download and install automatically.";
    if (!notes.empty()) msg += L"\n\n[Release notes]\n" + kz::widen(notes);
  } else {
    msg = (trigger == UpdateTrigger::Exit)
        ? (L"어린이zip 새 버전(v" + kz::widen(rel.version) + L")이 있습니다.\n종료 전 새로운 버전으로 자동 업데이트할까요?")
        : (L"어린이zip 새 버전(v" + kz::widen(rel.version) + L")이 출시되었습니다.\n지금 새로운 버전으로 자동 업데이트할까요?");
    msg += L"\n\n현재 버전: v" + kz::widen(outcome.currentVersion) + L"  →  최신 버전: v" + kz::widen(rel.version);
    msg += L"\n다운로드 파일: " + kz::widen(asset.name + sizeStr);
    msg += L"\n\n확인을 누르면 자동으로 다운로드하고 설치를 진행합니다.";
    if (!notes.empty()) msg += L"\n\n[주요 변경 사항]\n" + kz::widen(notes);
  }

  const int answer = MessageBoxW(window, msg.c_str(), L"어린이zip 자동 업데이트", MB_OKCANCEL | MB_ICONINFORMATION);
  if (answer != IDOK) return false;

  startUpdateDownload(outcome, trigger != UpdateTrigger::Exit, trigger == UpdateTrigger::Exit);
  return true;
}

void startUpdateCheck(UpdateTrigger trigger) {
  if (updateDownloadRunning.load()) {
    if (updateProgressWindow && IsWindow(updateProgressWindow)) SetForegroundWindow(updateProgressWindow);
    return;
  }
  if (updateCheckRunning.load()) {
    return;
  }
  if (updateCheckThread.joinable()) updateCheckThread.join();

  updateCheckRunning.store(true);
  const int timeoutMs = (trigger == UpdateTrigger::Exit) ? 3500 : 6500;
  const auto exePath = kz::fs::path(kz::win::executablePath());
  const std::string prevEtag = cachedReleaseEtag;
  const auto prevRelease = cachedReleaseInfo;

  updateCheckThread = std::thread([trigger, timeoutMs, exePath, prevEtag, prevRelease] {
    auto payload = std::make_unique<UpdateCheckPayload>();
    payload->trigger = trigger;
    payload->outcome = kz::win::updater::checkLatestGitHubRelease(
        kz::updater::kAppVersion, timeoutMs, exePath, prevEtag, prevRelease);
    updateCheckRunning.store(false);
    if (window && IsWindow(window)) {
      PostMessageW(window, UpdateCheckDone, 0, reinterpret_cast<LPARAM>(payload.release()));
    }
  });
}
void command(int id) {
  if(id==Cancel){if(engine)engine->cancel();return;}
  if(busy)return;
  try {
    if(id>=RecentFirst&&id<RecentFirst+10){auto index=static_cast<size_t>(id-RecentFirst);if(index>=recentFiles.size())return;archive=recentFiles[index];SetWindowTextW(password,L"");SetWindowTextW(pathText,archive.c_str());reload();return;}
    if(id==RecentClear){recentFiles.clear();RegDeleteTreeW(HKEY_CURRENT_USER,L"Software\\EoriniZip\\Recent");return;}
    if(id==NewAdminWindow){auto executable=kz::win::executablePath();ShellExecuteW(window,L"runas",executable.c_str(),nullptr,nullptr,SW_SHOWNORMAL);return;}
    if(id==ToggleTree){treeVisible=!treeVisible;preferences.showTree=treeVisible;if(!savePreferences())throw std::runtime_error("설정을 저장할 수 없습니다.");layout();return;}
    if(id==ToggleToolbar){preferences.showToolbar=!preferences.showToolbar;if(!savePreferences())throw std::runtime_error("설정을 저장할 수 없습니다.");layout();return;}
    if(id==CheckUpdates){startUpdateCheck(UpdateTrigger::Manual);return;}
    if(id==ViewSettings){DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_SETTINGS),window,settingsProcedure,5);return;}
    if(id==Preferences||id==ColorSettings){DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_SETTINGS),window,settingsProcedure,id==ColorSettings?5:0);return;}
    if(id==Exit){SendMessageW(window,WM_CLOSE,0,0);return;}
    if(id==About){std::wstring aboutText=std::wstring(L"어린이zip ")+kz::updater::kAppVersionW+L" · 네이티브 버전\n\nZIP / 7Z / TAR 압축 및 해제\nALZ / EGG / RAR 해제, ZPAQ 압축·해제\nEasyCrypt 2.4 / FEF(FocusOnCrypt) 복호화\n\n분할 메뉴의 서비스 이름은 용량 프리셋이며 현재 서비스의 업로드 한도를 보장하지 않습니다.";MessageBoxW(window,aboutText.c_str(),L"어린이zip 정보",MB_OK);return;}
    if(id==Home){showHome(!home);return;}
    if(id==CloseArchive){archive.clear();archiveEntries.clear();visibleEntries.clear();currentFolder.clear();TreeView_DeleteAllItems(tree);ListView_DeleteAllItems(list);SetWindowTextW(pathText,L"");SetWindowTextW(password,L"");showHome(true);return;}
    if(id==Topmost){onTop=!onTop;SetWindowPos(window,onTop?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE);return;}
    if(id==ToggleStatus){statusVisible=!statusVisible;preferences.showStatus=statusVisible;if(!savePreferences())throw std::runtime_error("설정을 저장할 수 없습니다.");ShowWindow(statusText,statusVisible?SW_SHOW:SW_HIDE);layout();return;}
    if(id==NewWindow||id==AppFolder){
      wchar_t executable[32768];GetModuleFileNameW(nullptr,executable,32768);
      auto target=id==NewWindow?kz::fs::path(executable):kz::fs::path(executable).parent_path();
      if(reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",target.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)throw std::runtime_error("창을 열 수 없습니다.");
      return;
    }
    if(id==HelpPage||id==IssuesPage||id==Website){
      const wchar_t* target=id==HelpPage?L"https://github.com/sjhdeux0114/EoriniZip#readme":id==IssuesPage?L"https://github.com/sjhdeux0114/EoriniZip/issues":L"https://github.com/sjhdeux0114/EoriniZip";
      ShellExecuteW(window,L"open",target,nullptr,nullptr,SW_SHOWNORMAL);return;
    }
    if(id==FindFile){if(archive.empty())return;DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_FIND),window,findProcedure,0);return;}
    if(id==SelectAll){ListView_SetItemState(list,-1,LVIS_SELECTED,LVIS_SELECTED);return;}
    if(id==CopyNames){copyNames();return;}
    if(id==Connect){auto files=choose(false);if(files.empty())return;engine=std::make_unique<kz::Engine>(files[0]);SetWindowTextW(statusText,L"7-Zip 엔진 연결됨");return;}
    if(id==DecryptEasy){auto files=choose(false);if(!files.empty())decryptFile(files[0]);return;}
    if(id==RepairZip){auto files=choose(false);if(files.empty())return;auto folders=choose(true);if(folders.empty())return;auto input=files[0],parent=folders[0];start([=]{return Result{{},false,"ZIP 로컬 항목 복구 및 검사 완료: "+engine->repairZip(input,parent).u8string()};},3);return;}
    if(id==Open){auto files=choose(false);if(files.empty())return;if(encryptedContainerFile(files[0])){decryptFile(files[0]);return;}archive=files[0];SetWindowTextW(password,L"");ListView_DeleteAllItems(list);SetWindowTextW(pathText,archive.c_str());reload();return;}
    if(id==Refresh){reload();return;}
    if(id==CreateFiles){createArchive();return;}
    if(id==CreateFolder){auto inputs=choose(true);if(!inputs.empty())createArchive(inputs);return;}
    if(archive.empty())throw std::runtime_error("압축파일을 먼저 여세요.");
    if(id==OpenFolder){ShellExecuteW(window,L"open",archive.parent_path().c_str(),nullptr,nullptr,SW_SHOWNORMAL);return;}
    if(id==DeleteArchive||id==DeleteArchivePermanent){
      if(archive.extension()==L".001")throw std::runtime_error("분할 파일은 탐색기에서 모든 볼륨을 함께 관리하세요.");
      auto path=archive.wstring();path.push_back(L'\0');path.push_back(L'\0');
      SHFILEOPSTRUCTW operation{};operation.hwnd=window;operation.wFunc=FO_DELETE;operation.pFrom=path.c_str();operation.fFlags=id==DeleteArchive?FOF_ALLOWUNDO:0;
      if(SHFileOperationW(&operation)!=0)throw std::runtime_error("압축 파일을 삭제하지 못했습니다.");
      if(!operation.fAnyOperationsAborted)command(CloseArchive);return;
    }
    if(id==SaveAs){
      if(archive.extension()==L".001")throw std::runtime_error("분할 파일은 모든 볼륨을 함께 복사해야 합니다. 압축 파일이 있는 폴더 열기를 이용하세요.");
      auto paths=choose(false,false,true,archive.filename().wstring());if(paths.empty())return;
      if(!kz::fs::copy_file(archive,paths[0],kz::fs::copy_options::none))throw std::runtime_error("복사하지 못했습니다.");
      SetWindowTextW(statusText,L"다른 이름으로 저장 완료");return;
    }
    const auto p=kz::narrow(text(password));const auto input=archive;
    if(id==SavePassword){
      auto secret=p;if(secret.empty()){std::wstring value;if(!askArchivePassword(value))return;secret=kz::narrow(value);SecureZeroMemory(value.data(),value.size()*sizeof(wchar_t));}
      if(MessageBoxW(window,L"현재 압축 파일의 암호를 이 Windows 사용자의 자격 증명 관리자에 저장할까요? INI 설정 파일에는 포함하지 않습니다.",L"암호 저장",MB_YESNO|MB_ICONQUESTION)==IDYES){kz::win::saveArchivePassword(input,secret);SetWindowTextW(statusText,L"현재 사용자 자격 증명 관리자에 암호를 저장했습니다.");}
      SecureZeroMemory(secret.data(),secret.size());return;
    }
    if(id==LoadPassword){auto secret=kz::win::loadArchivePassword(input);SetWindowTextW(password,kz::widen(secret).c_str());SecureZeroMemory(secret.data(),secret.size());reload();return;}
    if(id==DeletePassword){if(MessageBoxW(window,L"이 압축 파일에 저장한 암호를 자격 증명 관리자에서 삭제할까요?",L"저장 암호 삭제",MB_YESNO|MB_ICONQUESTION)==IDYES){kz::win::deleteArchivePassword(input);SetWindowTextW(statusText,L"저장 암호를 삭제했습니다.");}return;}
    if(id==RecoverPassword){
      auto files=choose(false);if(files.empty())return;auto candidatesFile=files[0];
      start([=]{
        if(kz::fs::file_size(candidatesFile)>4*1024*1024)throw std::runtime_error("암호 후보 파일은 UTF-8 텍스트 4 MiB 이하로 선택하세요.");
        std::ifstream file(candidatesFile,std::ios::binary);if(!file)throw std::runtime_error("암호 후보 파일을 읽을 수 없습니다.");
        std::vector<std::string> candidates;std::string line;bool first=true;
        while(std::getline(file,line)){if(first&&line.compare(0,3,"\xef\xbb\xbf")==0)line.erase(0,3);first=false;if(!line.empty()&&line.back()=='\r')line.pop_back();kz::widen(line);if(!line.empty())candidates.push_back(line);if(candidates.size()>10000)throw std::runtime_error("암호 후보는 10,000개 이하로 지정하세요.");}
        if(file.bad())throw std::runtime_error("암호 후보 읽기 오류입니다.");
        Result result;result.recoveredPassword=engine->recoverPassword(input,candidates);result.message="후보 목록에서 암호를 찾아 확인했습니다.";for(auto& candidate:candidates)SecureZeroMemory(candidate.data(),candidate.size());return result;
      },3);return;
    }
    if(id==EditComment){auto value=kz::widen(engine->comment(input));if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_COMMENT),window,commentProcedure,reinterpret_cast<LPARAM>(&value))==IDOK)commentTask(input,kz::narrow(value),p);return;}
    if(id==ScanArchive){
      wchar_t programFiles[32768];if(!GetEnvironmentVariableW(L"ProgramFiles",programFiles,32768))throw std::runtime_error("Windows Defender 경로를 찾을 수 없습니다.");
      auto scanner=kz::fs::path(programFiles)/L"Windows Defender/MpCmdRun.exe";
      if(!kz::fs::is_regular_file(scanner))throw std::runtime_error("Windows Defender 검사 도구가 설치되지 않았습니다.");
      start([=]{engine->scanFile(scanner,input);return Result{{},false,"Microsoft Defender 검사 완료: 탐지 보고 없음. 암호화된 내부 파일은 해제 후 별도로 검사하세요."};},3);return;
    }
    if(id==CopyFiles||id==ExternalEdit){
      std::vector<std::string> names;int row=-1;while((row=ListView_GetNextItem(list,row,LVNI_SELECTED))!=-1)names.push_back(visibleEntries.at(static_cast<size_t>(row)).name);
      if(names.empty()||(id==ExternalEdit&&names.size()!=1))throw std::runtime_error("작업할 항목을 선택하세요. 외부 편집은 파일 하나만 가능합니다.");
      transferTask(input,names,p,id==ExternalEdit);return;
    }
    if(id==PasteFiles){
      auto files=kz::win::clipboardFiles(window);std::vector<std::string> names;
      for(const auto& file:files){if(!kz::fs::is_regular_file(file)||kz::fs::is_symlink(file))throw std::runtime_error("붙여넣기는 일반 파일만 지원합니다. 폴더는 새로 압축을 사용하세요.");names.push_back(file.u8string());}
      if(names.empty())return;
      if(MessageBoxW(window,L"클립보드의 파일을 압축 파일 최상위에 추가합니다. 같은 내부 이름은 교체됩니다. 계속할까요?",L"파일 붙여넣기",MB_YESNO|MB_ICONQUESTION)==IDYES)editTask(input,"a",names,p);
      return;
    }
    if(id==PreviewEntry){int row=ListView_GetNextItem(list,-1,LVNI_SELECTED);if(row<0||ListView_GetNextItem(list,row,LVNI_SELECTED)>=0)throw std::runtime_error("미리볼 파일 하나를 선택하세요.");previewTask(input,visibleEntries.at(row).name,p);return;}
    if(id==AddEntries||id==DeleteEntries||id==RenameEntry){
      std::vector<std::string> names;
      if(id==AddEntries){auto files=choose(false,true);if(files.empty())return;for(const auto& file:files)names.push_back(file.u8string());
        if(MessageBoxW(window,L"선택한 파일을 압축 파일의 최상위에 추가합니다. 같은 이름의 내부 파일은 바뀝니다. 계속할까요?",L"파일 추가",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
      }else{
        int row=-1;while((row=ListView_GetNextItem(list,row,LVNI_SELECTED))!=-1)names.push_back(visibleEntries.at(static_cast<size_t>(row)).name);
        if(names.empty())throw std::runtime_error("수정할 항목을 먼저 선택하세요.");
        if(id==DeleteEntries&&MessageBoxW(window,L"선택한 항목을 압축 파일에서 삭제할까요?",L"파일 삭제",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
        if(id==RenameEntry){
          if(names.size()!=1)throw std::runtime_error("이름을 바꿀 항목 하나를 선택하세요.");
          auto old=names[0];std::replace(old.begin(),old.end(),'\\','/');while(!old.empty()&&old.back()=='/')old.pop_back();
          auto slash=old.rfind('/');auto prefix=slash==std::string::npos?std::string{}:old.substr(0,slash+1);
          auto name=kz::widen(old.substr(prefix.size()));
          if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_RENAME),window,renameProcedure,reinterpret_cast<LPARAM>(&name))!=IDOK)return;
          names.push_back(prefix+kz::narrow(name));
        }
      }
      editTask(input,id==AddEntries?"a":id==DeleteEntries?"d":"rn",names,p);return;
    }
    if(id==ExtractSelected){
      std::vector<std::string> selected;int row=-1;while((row=ListView_GetNextItem(list,row,LVNI_SELECTED))!=-1)selected.push_back(visibleEntries.at(static_cast<size_t>(row)).name);
      if(selected.empty()&&!currentFolder.empty())selected.push_back(currentFolder);
      if(selected.empty())throw std::runtime_error("해제할 파일이나 폴더를 먼저 선택하세요.");auto dirs=choose(true);if(dirs.empty())return;archiveTask(input,1,dirs[0],selected,p);return;
    }
    if(id==ExtractTreeFolder){
      if(currentFolder.empty())throw std::runtime_error("해제할 폴더를 먼저 선택하세요.");auto dirs=choose(true);if(dirs.empty())return;archiveTask(input,1,dirs[0],{currentFolder},p);return;
    }
    if(id==ExtractSmart||id==Extract){auto dirs=choose(true);if(dirs.empty())return;archiveTask(input,id==ExtractSmart?2:1,dirs[0],{},p);return;}
    if(id==Test)archiveTask(input,4,{}, {},p);  }catch(const std::exception& e){MessageBoxW(window,kz::widen(e.what()).c_str(),L"어린이zip",MB_OK|MB_ICONINFORMATION);}
}
HMENU menus() {
  HMENU bar=CreateMenu();
  auto add=[&](const wchar_t* name){HMENU m=CreatePopupMenu();auto translated=kz::ui::label(name);AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(m),translated.c_str());return m;};
  auto item=[](HMENU m,UINT id,const wchar_t* label){auto translated=kz::ui::label(label);AppendMenuW(m,MF_STRING,id,translated.c_str());};
  auto sep=[](HMENU m){AppendMenuW(m,MF_SEPARATOR,0,nullptr);};
  auto file=add(L"파일(&F)");
  item(file,Open,L"압축 파일 열기\tCtrl+O");recentMenu=CreatePopupMenu();AppendMenuW(file,MF_POPUP,reinterpret_cast<UINT_PTR>(recentMenu),L"최근 파일");item(file,CreateFiles,L"새로 압축\tCtrl+N");sep(file);
  item(file,CloseArchive,L"압축 파일 닫기\tF4");item(file,SaveAs,L"다른 이름으로 저장...");
  item(file,DeleteArchive,L"압축 파일 삭제\tCtrl+Del");item(file,DeleteArchivePermanent,L"압축 파일 완전 삭제\tShift+Ctrl+Del");
  item(file,OpenFolder,L"압축 파일이 있는 폴더 열기");item(file,Test,L"압축 파일 테스트\tCtrl+T");
  item(file,ScanArchive,L"Microsoft Defender로 압축 파일 검사\tCtrl+I");item(file,Extract,L"압축 풀기\tCtrl+E");item(file,ExtractSelected,L"선택한 항목 풀기...\tCtrl+Shift+E");item(file,ExtractSmart,L"알아서 풀기...");sep(file);
  item(file,NewWindow,L"새창 띄우기\tCtrl+Shift+N");item(file,NewAdminWindow,L"새창 띄우기(관리자 권한)\tCtrl+Alt+N");sep(file);item(file,Exit,L"종료\tCtrl+W");
  auto edit=add(L"편집(&E)");
  item(edit,RenameEntry,L"이름 바꾸기\tF2");item(edit,AddEntries,L"파일 추가\tIns");item(edit,DeleteEntries,L"파일 삭제\tDel");item(edit,EditComment,L"ZIP 압축 설명 편집\tCtrl+Shift+M");sep(edit);
  item(edit,CopyFiles,L"클립보드로 파일 복사하기\tCtrl+C");item(edit,PasteFiles,L"클립보드에서 파일 붙여 넣기\tCtrl+V");item(edit,ExternalEdit,L"텍스트 파일 외부 편집 후 반영...");
  item(edit,CopyNames,L"파일의 경로명을 클립보드로 복사");item(edit,SelectAll,L"모두 선택\tCtrl+A");
  auto find=add(L"찾기(&I)");item(find,FindFile,L"파일 찾기\tCtrl+F");
  auto settings=add(L"설정(&S)");item(settings,Preferences,L"환경 설정\tF5");item(settings,Connect,L"압축 엔진 연결...");sep(settings);item(settings,SavePassword,L"현재 파일 암호 저장...");item(settings,LoadPassword,L"저장한 암호 불러오기");item(settings,DeletePassword,L"현재 파일 저장 암호 삭제...");
  auto view=add(L"보기(&V)");item(view,Home,L"시작 화면\tF6");item(view,ToggleTree,L"트리 컨트롤\tF7");item(view,EditComment,L"ZIP 압축 설명\tF8");
  item(view,PreviewEntry,L"선택 파일 미리보기");item(view,ToggleStatus,L"상태 표시줄");item(view,ToggleToolbar,L"툴바");item(view,ViewSettings,L"파일 목록 글꼴/칼럼 설정...");sep(view);
  item(view,Topmost,L"항상 위에 표시");item(view,ColorSettings,L"색상 설정...");item(view,Refresh,L"압축 파일 다시 읽기");
  auto tools=add(L"도구(&T)");item(tools,RepairZip,L"ZIP 중앙 디렉터리 복구 (비암호화 store/deflate)...");item(tools,RecoverPassword,L"암호 후보 목록으로 복구 (UTF-8, 한 줄에 하나)...");sep(tools);
  item(tools,DecryptEasy,L"EasyCrypt / FEF 암호화 파일 해제...");sep(tools);item(tools,Cancel,L"작업 취소");
  auto help=add(L"도움말(&A)");item(help,About,L"정보\tF1");item(help,AppFolder,L"프로그램 설치 폴더 열기");sep(help);
  item(help,HelpPage,L"도움말 페이지 열기");item(help,CheckUpdates,L"업데이트 확인...");item(help,IssuesPage,L"문의 / 오류 신고");item(help,Website,L"홈페이지 열기");return bar;
}
void updateMenus() {
  if(recentMenu){while(GetMenuItemCount(recentMenu)>0)DeleteMenu(recentMenu,0,MF_BYPOSITION);
    for(size_t i=0;i<recentFiles.size();++i){auto label=recentFiles[i].wstring();for(size_t p=0;(p=label.find(L'&',p))!=std::wstring::npos;p+=2)label.insert(p,1,L'&');AppendMenuW(recentMenu,MF_STRING|(busy?MF_GRAYED:0),RecentFirst+i,label.c_str());}
    AppendMenuW(recentMenu,MF_STRING|(busy||recentFiles.empty()?MF_GRAYED:0),RecentClear,L"최근 파일 목록 지우기");
  }
  HMENU m=GetMenu(window);
  for(int id=Open;id<=LastCommand;++id)EnableMenuItem(m,id,MF_BYCOMMAND|(busy&&id!=Cancel?MF_GRAYED:MF_ENABLED));
  for(int id:{SavePassword,LoadPassword,DeletePassword,RecoverPassword,ScanArchive,CopyFiles,PreviewEntry,DeleteArchive,DeleteArchivePermanent,CloseArchive,SaveAs,OpenFolder,Test,Extract,ExtractSelected,ExtractSmart,ExtractTreeFolder,FindFile,SelectAll,CopyNames,Refresh})
    EnableMenuItem(m,id,MF_BYCOMMAND|(!busy&&!archive.empty()?MF_ENABLED:MF_GRAYED));
  bool editable=!busy&&(archive.extension()==L".zip"||archive.extension()==L".7z"||archive.extension()==L".ZIP"||archive.extension()==L".7Z");
  for(int id:{AddEntries,DeleteEntries,RenameEntry,PasteFiles,ExternalEdit})EnableMenuItem(m,id,MF_BYCOMMAND|(editable?MF_ENABLED:MF_GRAYED));
  EnableMenuItem(m,EditComment,MF_BYCOMMAND|(!busy&&_wcsicmp(archive.extension().c_str(),L".zip")==0?MF_ENABLED:MF_GRAYED));
  CheckMenuItem(m,ToggleTree,MF_BYCOMMAND|(treeVisible?MF_CHECKED:MF_UNCHECKED));
  CheckMenuItem(m,Home,MF_BYCOMMAND|(home?MF_CHECKED:MF_UNCHECKED));
  CheckMenuItem(m,Topmost,MF_BYCOMMAND|(onTop?MF_CHECKED:MF_UNCHECKED));
  CheckMenuItem(m,ToggleStatus,MF_BYCOMMAND|(statusVisible?MF_CHECKED:MF_UNCHECKED));
  CheckMenuItem(m,ToggleToolbar,MF_BYCOMMAND|(preferences.showToolbar?MF_CHECKED:MF_UNCHECKED));
}void paintHomeButton(DRAWITEMSTRUCT* d) {
  HDC dc=d->hDC;RECT r=d->rcItem;
  bool pressed=(d->itemState&ODS_SELECTED);
  bool disabled=(d->itemState&ODS_DISABLED);
  HBRUSH cardBrush=CreateSolidBrush(pressed?RGB(239,246,255):RGB(255,255,255));
  HPEN borderPen=CreatePen(PS_SOLID,px(1),pressed?RGB(59,130,246):RGB(226,232,240));
  auto oldBrush=SelectObject(dc,cardBrush);auto oldPen=SelectObject(dc,borderPen);
  RoundRect(dc,r.left,r.top,r.right,r.bottom,px(12),px(12));
  SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(cardBrush);DeleteObject(borderPen);
  int cx=(r.right+r.left)/2;int cy=r.top+px(46);
  HPEN iconPen=CreatePen(PS_SOLID,px(2),disabled?RGB(148,163,184):RGB(37,99,235));
  oldPen=SelectObject(dc,iconPen);oldBrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
  if(d->CtlID==Open){
    RoundRect(dc,cx-px(20),cy-px(14),cx+px(20),cy+px(16),px(4),px(4));
    MoveToEx(dc,cx-px(20),cy-px(6),nullptr);LineTo(dc,cx+px(20),cy-px(6));
    MoveToEx(dc,cx-px(8),cy+px(5),nullptr);LineTo(dc,cx+px(8),cy+px(5));
    MoveToEx(dc,cx+px(3),cy,nullptr);LineTo(dc,cx+px(8),cy+px(5));LineTo(dc,cx+px(3),cy+px(10));
  } else {
    RoundRect(dc,cx-px(18),cy-px(16),cx+px(18),cy+px(18),px(4),px(4));
    for(int i=0;i<4;++i){int yPos=cy-px(10)+i*px(6);MoveToEx(dc,cx-px(3),yPos,nullptr);LineTo(dc,cx+px(3),yPos);}
  }
  SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(iconPen);
  SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);
  SetTextColor(dc,disabled?RGB(148,163,184):(pressed?RGB(29,78,216):RGB(30,41,59)));
  RECT textR=r;textR.top+=px(82);
  DrawTextW(dc,d->CtlID==Open?L"압축 파일 열기":L"새로 압축하기",-1,&textR,DT_CENTER|DT_TOP|DT_SINGLELINE);
  if(d->itemState&ODS_FOCUS){RECT focusR=r;InflateRect(&focusR,-px(4),-px(4));DrawFocusRect(dc,&focusR);}
}
LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
  switch(msg) {
    case WM_CREATE:{
      window=hwnd;DragAcceptFiles(hwnd,TRUE);
      for(int i=0;i<10;++i){wchar_t value[32768]{};DWORD size=sizeof(value);auto name=std::to_wstring(i);if(RegGetValueW(HKEY_CURRENT_USER,L"Software\\EoriniZip\\Recent",name.c_str(),RRF_RT_REG_SZ,nullptr,value,&size)==ERROR_SUCCESS)recentFiles.emplace_back(value);}
      loadPreferences();treeVisible=preferences.showTree;statusVisible=preferences.showStatus;HDC dc=GetDC(hwnd);dpi=GetDeviceCaps(dc,LOGPIXELSX);ReleaseDC(hwnd,dc);
      SetWindowTextW(hwnd,L"어린이zip");
      font=CreateFontW(-px(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
      footerBrush=CreateSolidBrush(RGB(255,255,255));SetMenu(hwnd,menus());
      logo=control(L"STATIC",L"",SS_ICON);SendMessageW(logo,STM_SETICON,reinterpret_cast<WPARAM>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),IMAGE_ICON,px(60),px(60),LR_SHARED)),0);
      homeOpen=control(L"BUTTON",L"압축 파일 열기",BS_OWNERDRAW|WS_TABSTOP,Open);
      homeCreate=control(L"BUTTON",L"새로 압축하기",BS_OWNERDRAW|WS_TABSTOP,CreateFiles);
      // Workspace IDs differ for duplicate home buttons; commands route to the same actions.
      const wchar_t* labels[]={L"열기",L"새 압축",L"폴더 압축",L"압축 풀기",L"선택 풀기",L"검사",L"취소",L"다시 읽기",L"기본 화면"};
      const int ids[]={Open,CreateFiles,CreateFolder,Extract,ExtractSelected,Test,Cancel,Refresh,Home};
      for(int i=0;i<9;++i){auto b=control(L"BUTTON",labels[i],WS_TABSTOP,ids[i]+1000);workspace.push_back(b);controls.push_back(b);}
      pathText=control(L"STATIC",L"",SS_PATHELLIPSIS);
      passwordLabel=control(L"STATIC",L"비밀번호",0);
      password=control(L"EDIT",L"",WS_BORDER|ES_PASSWORD|ES_AUTOHSCROLL|WS_TABSTOP);
      SendMessageW(password,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"입력 후 다시 읽기"));
      tree=control(WC_TREEVIEWW,L"",TVS_HASBUTTONS|TVS_HASLINES|TVS_LINESATROOT|TVS_SHOWSELALWAYS|WS_BORDER|WS_TABSTOP);
      list=control(WC_LISTVIEWW,L"",LVS_REPORT|LVS_SHOWSELALWAYS|LVS_SHAREIMAGELISTS|WS_BORDER|WS_TABSTOP);
      entryImages=ImageList_Create(px(16),px(16),ILC_COLOR32|ILC_MASK,2,0);
      if(entryImages){
        const SHSTOCKICONID stockIcons[]={SIID_FOLDER,SIID_DOCNOASSOC};int* indexes[]={&folderIcon,&fileIcon};
        for(int i=0;i<2;++i){SHSTOCKICONINFO info{};info.cbSize=sizeof(info);
          if(SUCCEEDED(SHGetStockIconInfo(stockIcons[i],SHGSI_ICON|SHGSI_SMALLICON,&info))){*indexes[i]=ImageList_AddIcon(entryImages,info.hIcon);DestroyIcon(info.hIcon);}
        }
        ListView_SetImageList(list,entryImages,LVSIL_SMALL);TreeView_SetImageList(tree,entryImages,TVSIL_NORMAL);
      }
      applyModernTheme(list);applyModernTheme(tree);
      ListView_SetExtendedListViewStyle(list,LVS_EX_DOUBLEBUFFER|(preferences.fullRow?LVS_EX_FULLROWSELECT:0)|(preferences.grid?LVS_EX_GRIDLINES:0));
      const wchar_t* columns[]={L"이름",L"원본 크기 (B)",L"압축 크기 (B)",L"수정 날짜",L"암호"};int widths[]={280,120,120,170,60};
      for(int i=0;i<5;++i){auto label=kz::ui::label(columns[i]);LVCOLUMNW c{};c.mask=LVCF_TEXT|LVCF_WIDTH;c.pszText=label.data();c.cx=px(widths[i]);ListView_InsertColumn(list,i,&c);}
      workspace.insert(workspace.end(),{pathText,passwordLabel,password,tree,list});controls.insert(controls.end(),{homeOpen,homeCreate,password});
      statusText=control(L"STATIC",L"어린이zip · 설정 메뉴에서 압축 엔진을 연결하세요.",SS_LEFT|SS_PATHELLIPSIS);
      applyViewPreferences();
      wchar_t executablePath[32768];GetModuleFileNameW(nullptr,executablePath,32768);auto appDir=kz::fs::path(executablePath).parent_path();
      for(const auto& candidate:{appDir/L"7zip/7z.exe",appDir.parent_path()/L"vendor/7zip/7z.exe",kz::fs::path(L"C:/Program Files/7-Zip/7z.exe")})
        if(kz::fs::exists(candidate)){engine=std::make_unique<kz::Engine>(candidate);SetWindowTextW(statusText,L"어린이zip · 압축파일을 열거나 새로 압축해 보세요.");break;}
      showHome(preferences.startHome);ShowWindow(statusText,statusVisible?SW_SHOW:SW_HIDE);return 0;
    }
    case WM_SIZE:layout();InvalidateRect(hwnd,nullptr,TRUE);return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{
      PAINTSTRUCT ps;HDC dc=BeginPaint(hwnd,&ps);RECT r;GetClientRect(hwnd,&r);
      if(home){
        HBRUSH bg=CreateSolidBrush(RGB(248,249,250));FillRect(dc,&r,bg);DeleteObject(bg);
      }else FillRect(dc,&r,reinterpret_cast<HBRUSH>(COLOR_WINDOW+1));
      r.top=r.bottom-px(36);FillRect(dc,&r,footerBrush);
      HPEN divPen=CreatePen(PS_SOLID,1,RGB(226,232,240));auto oldP=SelectObject(dc,divPen);
      MoveToEx(dc,r.left,r.top,nullptr);LineTo(dc,r.right,r.top);SelectObject(dc,oldP);DeleteObject(divPen);
      EndPaint(hwnd,&ps);return 0;
    }
    case WM_CTLCOLORSTATIC:if(reinterpret_cast<HWND>(lp)==statusText){SetTextColor(reinterpret_cast<HDC>(wp),RGB(71,85,105));SetBkColor(reinterpret_cast<HDC>(wp),RGB(255,255,255));return reinterpret_cast<LRESULT>(footerBrush);}break;
    case WM_DRAWITEM:paintHomeButton(reinterpret_cast<DRAWITEMSTRUCT*>(lp));return TRUE;
    case Startup:{
      int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
      if(argv&&argc>=3){
        std::wstring mode=argv[1];kz::fs::path input=argv[2];
        try{
          std::vector<kz::fs::path> inputs;for(int i=2;i<argc;++i)inputs.emplace_back(argv[i]);
          if(encryptedContainerFile(input)&&(mode==L"--open"||mode==L"--extract-here"||mode==L"--extract-folder"||mode==L"--extract-smart"))decryptFile(input);
          else if(mode==L"--compress")createArchive(inputs);
          else if(mode==L"--compress-each"){start([inputs]{auto results=engine->createEach(inputs);return Result{{},false,std::to_string(results.size())+"개 개별 압축 완료"};},1);}
          else if(mode==L"--extract-each"){batchExtractTask(inputs);}
          else if(mode==L"--compress-quick"){
            start([inputs] {return Result{{},false,"압축 완료: "+engine->createQuick(inputs).u8string()};},1);
          }
          else if(mode==L"--open"||mode==L"--extract-folder"||mode==L"--extract-here"||mode==L"--extract-smart"){
            archive=input;SetWindowTextW(pathText,archive.c_str());showHome(false);
            if(mode==L"--open")reload();
            else archiveTask(input,mode==L"--extract-here"?1:mode==L"--extract-smart"?2:3);


          }
        }catch(const std::exception& e){SetWindowTextW(statusText,kz::widen(e.what()).c_str());}
      }
      if(preferences.checkUpdates)startUpdateCheck(UpdateTrigger::Startup);
      if(argv)LocalFree(argv);return 0;
    }
    case WM_DROPFILES:{
      auto drop=reinterpret_cast<HDROP>(wp);std::vector<kz::fs::path> files;
      for(UINT i=0,count=DragQueryFileW(drop,0xffffffff,nullptr,0);i<count;++i){auto length=DragQueryFileW(drop,i,nullptr,0);std::wstring path(length+1,L'\0');DragQueryFileW(drop,i,path.data(),length+1);path.resize(length);files.emplace_back(path);}
      DragFinish(drop);if(busy||files.empty())return 0;
      try{auto ext=files[0].extension().wstring();std::transform(ext.begin(),ext.end(),ext.begin(),::towlower);
        const auto& supported=kz::win::extensions();
        if(files.size()==1&&std::find(supported.begin(),supported.end(),ext)!=supported.end()){
          if(encryptedContainerFile(files[0]))decryptFile(files[0]);else{archive=files[0];SetWindowTextW(password,L"");SetWindowTextW(pathText,archive.c_str());reload();}
        }else createArchive(files);
      }catch(const std::exception& e){MessageBoxW(window,kz::widen(e.what()).c_str(),L"어린이zip",MB_OK|MB_ICONERROR);}return 0;
    }
    case WM_NOTIFY:{
      auto header=reinterpret_cast<NMHDR*>(lp);
      if(header->hwndFrom==list&&header->code==LVN_COLUMNCLICK){auto column=reinterpret_cast<NMLISTVIEW*>(lp)->iSubItem;if(column==sortColumn)sortAscending=!sortAscending;else{sortColumn=column;sortAscending=true;}displayFolder(currentFolder);return 0;}
      if(header->hwndFrom==tree&&header->code==TVN_SELCHANGEDW&&!buildingTree){
        auto change=reinterpret_cast<NMTREEVIEWW*>(lp);auto index=static_cast<size_t>(change->itemNew.lParam);
        if(index<treePaths.size())displayFolder(treePaths[index]);return 0;
      }
      if(header->hwndFrom==list&&header->code==NM_DBLCLK){
        int row=ListView_GetNextItem(list,-1,LVNI_SELECTED);
        if(row>=0&&static_cast<size_t>(row)<visibleEntries.size()&&visibleEntries[row].directory){
          auto it=treeItems.find(visibleEntries[row].name);if(it!=treeItems.end()){TreeView_SelectItem(tree,it->second);TreeView_Expand(tree,it->second,TVE_EXPAND);}
        }return 0;
      }
      break;
    }
    case WM_INITMENUPOPUP:updateMenus();return 0;
    case WM_CONTEXTMENU:{
      if(busy||archive.empty())break;
      HWND target=reinterpret_cast<HWND>(wp);
      if(target!=tree&&target!=list)break;
      POINT pt{static_cast<int>(static_cast<short>(LOWORD(lp))),static_cast<int>(static_cast<short>(HIWORD(lp)))};
      bool keyboard=(pt.x==-1&&pt.y==-1);
      auto addItem=[](HMENU menu,UINT id,const wchar_t* label){auto text=kz::ui::label(label);AppendMenuW(menu,MF_STRING,id,text.c_str());};
      HMENU popup=CreatePopupMenu();
      if(!popup)break;
      if(target==tree){
        HTREEITEM hitItem=nullptr;
        if(!keyboard){
          POINT client=pt;ScreenToClient(tree,&client);
          TVHITTESTINFO hit{};hit.pt=client;
          hitItem=TreeView_HitTest(tree,&hit);
          if(hitItem)TreeView_SelectItem(tree,hitItem);
        }else{
          hitItem=TreeView_GetSelection(tree);
          RECT rc{};if(hitItem&&TreeView_GetItemRect(tree,hitItem,&rc,TRUE)){pt={rc.left,rc.bottom};ClientToScreen(tree,&pt);}
          else{GetWindowRect(tree,&rc);pt={rc.left+px(16),rc.top+px(16)};}
        }
        if(!currentFolder.empty())addItem(popup,ExtractTreeFolder,L"이 폴더만 압축 풀기...");
        addItem(popup,Extract,L"전체 압축 풀기...");
        AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
        addItem(popup,Refresh,L"압축 파일 다시 읽기");
      }else{
        if(!keyboard){
          POINT client=pt;ScreenToClient(list,&client);
          LVHITTESTINFO hit{};hit.pt=client;
          int index=ListView_HitTest(list,&hit);
          if(index>=0&&!(ListView_GetItemState(list,index,LVIS_SELECTED)&LVIS_SELECTED)){
            ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_SetItemState(list,index,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
          }
        }else{
          int row=ListView_GetNextItem(list,-1,LVNI_SELECTED);
          RECT rc{};if(row>=0&&ListView_GetItemRect(list,row,&rc,LVIR_LABEL)){pt={rc.left,rc.bottom};ClientToScreen(list,&pt);}
          else{GetWindowRect(list,&rc);pt={rc.left+px(16),rc.top+px(16)};}
        }
        int selectedCount=ListView_GetSelectedCount(list);
        bool editable=!busy&&(archive.extension()==L".zip"||archive.extension()==L".7z"||archive.extension()==L".ZIP"||archive.extension()==L".7Z");
        if(selectedCount>0){
          addItem(popup,ExtractSelected,L"선택한 항목 풀기...");
          if(selectedCount==1){
            int row=ListView_GetNextItem(list,-1,LVNI_SELECTED);
            if(row>=0&&static_cast<size_t>(row)<visibleEntries.size()&&!visibleEntries[row].directory)
              addItem(popup,PreviewEntry,L"선택 파일 미리보기");
          }
          AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
          addItem(popup,CopyFiles,L"클립보드로 파일 복사하기");
          addItem(popup,CopyNames,L"파일의 경로명을 클립보드로 복사");
          if(editable){
            AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
            if(selectedCount==1)addItem(popup,RenameEntry,L"이름 바꾸기");
            addItem(popup,DeleteEntries,L"파일 삭제");
          }
        }else{
          if(!currentFolder.empty())addItem(popup,ExtractTreeFolder,L"현재 폴더만 압축 풀기...");
          addItem(popup,Extract,L"전체 압축 풀기...");
          AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
          if(editable)addItem(popup,AddEntries,L"파일 추가");
          addItem(popup,SelectAll,L"모두 선택");
        }
      }
      UINT chosen=TrackPopupMenu(popup,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,hwnd,nullptr);
      DestroyMenu(popup);
      if(chosen)command(static_cast<int>(chosen));
      return 0;
    }
    case WM_COMMAND:{
      int id=LOWORD(wp);if(id>=Open+1000&&id<=LastCommand+1000)id-=1000;
      if((HIWORD(wp)==0||HIWORD(wp)==1)&&((id>=Open&&id<=LastCommand)||(id>=RecentFirst&&id<=RecentClear)))command(id);return 0;
    }
    case Finished:{
      std::unique_ptr<Result> result(reinterpret_cast<Result*>(lp));if(worker.joinable())worker.join();busy=false;
      for(auto c:controls)EnableWindow(c,TRUE);if(result->listing){rememberArchive();showHome(false);display(result->entries);}
      if(!result->recoveredPassword.empty()){
        if(progressWindow){KillTimer(progressWindow,1);DestroyWindow(progressWindow);progressWindow=nullptr;}EnableWindow(window,TRUE);
        SetWindowTextW(password,kz::widen(result->recoveredPassword).c_str());SecureZeroMemory(result->recoveredPassword.data(),result->recoveredPassword.size());reload();return 0;
      }
      if(!result->clipboardRoot.empty()||!result->editFile.empty()){
        if(progressWindow){KillTimer(progressWindow,1);DestroyWindow(progressWindow);progressWindow=nullptr;}EnableWindow(window,TRUE);
        try{
          if(!result->clipboardRoot.empty()){
            std::vector<kz::fs::path> files;for(const auto& entry:kz::fs::directory_iterator(result->clipboardRoot))files.push_back(entry.path());
            kz::win::copyFilesClipboard(window,files);clipboardRoots.push_back(result->clipboardRoot);
            SetWindowTextW(statusText,kz::widen(result->message).c_str());return 0;
          }
          wchar_t system[MAX_PATH];GetSystemDirectoryW(system,MAX_PATH);auto editor=kz::fs::path(system)/L"notepad.exe";
          auto arguments=kz::quoteWindows(result->editFile.wstring());
          if(reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",editor.c_str(),arguments.c_str(),nullptr,SW_SHOWNORMAL))<=32)throw std::runtime_error("메모장을 시작하지 못했습니다.");
          if(MessageBoxW(window,L"메모장에서 편집하고 저장한 뒤 파일을 닫으세요.\n\n저장된 변경 내용을 압축 파일에 반영할까요? 아니요를 누르면 원본을 유지합니다.",L"외부 편집 반영",MB_YESNO|MB_ICONQUESTION)==IDYES){
            auto data=std::make_shared<Result>(std::move(*result));
            start([data]{
              try{
                if(kz::fs::file_size(data->editArchive)!=data->editSize||kz::fs::last_write_time(data->editArchive)!=data->editStamp)throw std::runtime_error("편집 중 압축 파일이 바뀌었습니다. 원본을 다시 열어 주세요.");
                engine->edit(data->editArchive,"replace",{data->editName,data->editFile.u8string()},data->editPassword);
                Result done{engine->list(data->editArchive,data->editPassword),true,"외부 편집 내용 반영 및 무결성 검사 완료"};std::error_code ec;kz::fs::remove_all(data->editRoot,ec);return done;
              }catch(...){std::error_code ec;kz::fs::remove_all(data->editRoot,ec);throw;}
            },1);return 0;
          }
          std::error_code ec;kz::fs::remove_all(result->editRoot,ec);SetWindowTextW(statusText,L"외부 편집 반영을 취소했습니다.");
        }catch(const std::exception& e){std::error_code ec;if(!result->clipboardRoot.empty())kz::fs::remove_all(result->clipboardRoot,ec);if(!result->editRoot.empty())kz::fs::remove_all(result->editRoot,ec);MessageBoxW(window,kz::widen(e.what()).c_str(),L"어린이zip",MB_OK|MB_ICONERROR);}
        return 0;
      }
      if(!result->previewFile.empty()){
        if(progressWindow){KillTimer(progressWindow,1);DestroyWindow(progressWindow);progressWindow=nullptr;}EnableWindow(window,TRUE);
        kz::win::showPreview(window,result->previewFile);std::error_code ec;kz::fs::remove_all(result->previewRoot,ec);SetWindowTextW(statusText,L"미리보기 완료");return 0;
      }
      if(result->passwordNeeded&&passwordRetry){
        if(progressWindow){KillTimer(progressWindow,1);DestroyWindow(progressWindow);progressWindow=nullptr;}
        EnableWindow(window,TRUE);SetActiveWindow(window);
        auto retry=std::move(passwordRetry);std::wstring secret;
        if(askArchivePassword(secret)){
          auto value=kz::narrow(secret);SecureZeroMemory(secret.data(),secret.size()*sizeof(wchar_t));secret.clear();retry(std::move(value));
        }else SetWindowTextW(statusText,L"암호 입력을 취소했습니다.");
        return 0;
      }
      SetWindowTextW(statusText,kz::widen(result->message).c_str());
      if(progressWindow){
        KillTimer(progressWindow,1);SetWindowTextW(progressWindow,result->success?L"작업 완료 - 어린이zip":L"작업 중단 - 어린이zip");
        SetDlgItemTextW(progressWindow,IDC_PROGRESS_STATUS,kz::widen(result->message).c_str());
        SendDlgItemMessageW(progressWindow,IDC_PROGRESS_BAR,PBM_SETMARQUEE,FALSE,0);
        auto bar=GetDlgItem(progressWindow,IDC_PROGRESS_BAR);
        SetWindowLongPtrW(bar,GWL_STYLE,GetWindowLongPtrW(bar,GWL_STYLE)&~PBS_MARQUEE);
        if(result->success)SendMessageW(bar,PBM_SETPOS,100,0);
        else SendMessageW(bar,PBM_SETSTATE,PBST_ERROR,0);
        auto elapsed=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-jobStarted).count();
        SetWindowTextW(progressWindow,((result->success?L"완료":L"중단")+std::wstring(L" · 소요 ")+durationText(elapsed)+L" - 어린이zip").c_str());
        SetDlgItemTextW(progressWindow,IDCANCEL,L"닫기");EnableWindow(GetDlgItem(progressWindow,IDCANCEL),TRUE);
        if(result->success&&(result->listing||(jobKind==1&&preferences.closeAfterCreate)||(jobKind==2&&preferences.closeAfterExtract)))SendMessageW(progressWindow,WM_CLOSE,0,0);
      }
      if(pendingStartupOutcome.has_value()&&!busy&&!checkingExitUpdate&&!allowDirectClose&&!updateDownloadRunning.load()){
        auto pending=std::move(*pendingStartupOutcome);
        pendingStartupOutcome.reset();
        confirmAndStartUpdate(pending,UpdateTrigger::Startup);
      }
      return 0;
    }
    case UpdateCheckDone:{
      std::unique_ptr<UpdateCheckPayload> payload(reinterpret_cast<UpdateCheckPayload*>(lp));
      if(updateCheckThread.joinable())updateCheckThread.join();
      if(!payload)return 0;
      const auto& outcome=payload->outcome;
      if(!outcome.etag.empty())cachedReleaseEtag=outcome.etag;
      if(outcome.release.has_value())cachedReleaseInfo=outcome.release;

      const UpdateTrigger effectiveTrigger=checkingExitUpdate?UpdateTrigger::Exit:payload->trigger;
      if(effectiveTrigger==UpdateTrigger::Exit){
        checkingExitUpdate=false;
        pendingStartupOutcome.reset();
        if(outcome.updateAvailable&&outcome.asset.has_value()){
          if(confirmAndStartUpdate(outcome,UpdateTrigger::Exit))return 0;
        }
        allowDirectClose=true;
        DestroyWindow(hwnd);
        return 0;
      }

      if(effectiveTrigger==UpdateTrigger::Startup){
        if(outcome.updateAvailable&&outcome.asset.has_value()){
          if(busy){
            pendingStartupOutcome=outcome;
          }else{
            confirmAndStartUpdate(outcome,UpdateTrigger::Startup);
          }
        }
        return 0;
      }

      // Manual check (Help -> Check for updates...)
      if(outcome.updateAvailable&&outcome.asset.has_value()){
        confirmAndStartUpdate(outcome,UpdateTrigger::Manual);
      }else if(outcome.updateAvailable&&outcome.release.has_value()){
        std::wstring infoText=kz::ui::english
            ?(L"Version v"+kz::widen(outcome.release->version)+L" is available, but no Windows installation package was found in the release.")
            :(L"새 버전(v"+kz::widen(outcome.release->version)+L")이 출시되었지만 Windows용 설치 파일이 릴리즈에 없습니다.");
        MessageBoxW(hwnd,infoText.c_str(),L"어린이zip 자동 업데이트",MB_OK|MB_ICONINFORMATION);
      }else if(outcome.release.has_value()){
        std::wstring infoText=kz::ui::english
            ?(L"You are already using the latest version (v"+kz::widen(outcome.currentVersion)+L").")
            :(L"현재 최신 버전(v"+kz::widen(outcome.currentVersion)+L")을 사용 중입니다.");
        MessageBoxW(hwnd,infoText.c_str(),L"어린이zip 자동 업데이트",MB_OK|MB_ICONINFORMATION);
      }else{
        std::wstring errText=outcome.errorMessage.empty()
            ?(kz::ui::english?L"Unable to retrieve release information from GitHub.":L"GitHub에서 릴리즈 정보를 가져올 수 없습니다.")
            :(kz::ui::english?L"Failed to check for updates:\n":L"업데이트 확인에 실패했습니다:\n")+kz::widen(outcome.errorMessage);
        MessageBoxW(hwnd,errText.c_str(),L"어린이zip 자동 업데이트",MB_OK|MB_ICONWARNING);
      }
      return 0;
    }
    case UpdateProgressMsg:{
      if(!updateProgressWindow||!IsWindow(updateProgressWindow))return 0;
      kz::win::updater::DownloadProgress p{};
      {
        std::lock_guard<std::mutex> lock(updateProgressMutex);
        p=latestUpdateProgress;
      }
      const int permille=(p.totalBytes>0)?static_cast<int>(std::min<uint64_t>(1000,(p.receivedBytes*1000)/p.totalBytes)):0;
      const int pct=permille/10;
      SendDlgItemMessageW(updateProgressWindow,IDC_UPDATE_BAR,PBM_SETPOS,permille,0);
      std::wstring statusLabel=kz::ui::english
          ?(L"Downloading new version... ("+std::to_wstring(p.streamCount)+L"x streams)")
          :(L"새 버전 다운로드 중... ("+std::to_wstring(p.streamCount)+L"스트림 병렬)");
      std::string detail=p.totalBytes>0
          ?(kz::updater::formatBytes(p.receivedBytes)+" / "+kz::updater::formatBytes(p.totalBytes)+
            " · "+kz::updater::formatBytes(static_cast<uint64_t>(std::max(0.0,p.bytesPerSec)))+"/s · "+std::to_string(pct)+"%")
          :(kz::updater::formatBytes(p.receivedBytes)+" · "+kz::updater::formatBytes(static_cast<uint64_t>(std::max(0.0,p.bytesPerSec)))+"/s");
      SetDlgItemTextW(updateProgressWindow,IDC_UPDATE_STATUS,statusLabel.c_str());
      SetDlgItemTextW(updateProgressWindow,IDC_UPDATE_DETAIL,kz::widen(detail).c_str());
      return 0;
    }
    case UpdateDownloadDone:{
      std::unique_ptr<UpdateDownloadResult> result(reinterpret_cast<UpdateDownloadResult*>(lp));
      if(updateDownloadThread.joinable())updateDownloadThread.join();
      updateDownloadRunning.store(false);
      if(updateProgressWindow){
        DestroyWindow(updateProgressWindow);
        updateProgressWindow=nullptr;
      }
      EnableWindow(hwnd,TRUE);
      SetActiveWindow(hwnd);
      if(!result)return 0;

      if(result->success){
        try{
          kz::win::updater::launchDeferredWindowsUpdate(
              result->downloadedPath,
              kz::fs::path(kz::win::executablePath()),
              result->isPortable,
              result->relaunch);
          allowDirectClose=true;
          DestroyWindow(hwnd);
          return 0;
        }catch(const std::exception& e){
          result->success=false;
          result->errorMessage=e.what();
        }
      }

      if(result->cancelled){
        SetWindowTextW(statusText,kz::ui::english?L"Update download cancelled.":L"업데이트 다운로드를 취소했습니다.");
        if(result->closeAfter){
          allowDirectClose=true;
          DestroyWindow(hwnd);
        }
        return 0;
      }

      std::wstring errMsg=kz::ui::english
          ?(L"An error occurred while downloading or preparing the update.\n\n"+kz::widen(result->errorMessage)+L"\n\nOpen the GitHub release page to download manually?")
          :(L"업데이트 다운로드 또는 설치 준비 중 오류가 발생했습니다.\n\n"+kz::widen(result->errorMessage)+L"\n\nGitHub 릴리즈 페이지를 열어 직접 다운로드할까요?");
      if(MessageBoxW(hwnd,errMsg.c_str(),L"어린이zip 자동 업데이트",MB_YESNO|MB_ICONERROR)==IDYES){
        ShellExecuteW(hwnd,L"open",kz::widen(result->releaseUrl).c_str(),nullptr,nullptr,SW_SHOWNORMAL);
      }
      if(result->closeAfter){
        allowDirectClose=true;
        DestroyWindow(hwnd);
      }
      return 0;
    }
    case WM_GETMINMAXINFO:{auto info=reinterpret_cast<MINMAXINFO*>(lp);info->ptMinTrackSize={px(730),px(460)};return 0;}
    case WM_CLOSE:{
      if(updateDownloadRunning.load()){
        if(updateProgressWindow&&IsWindow(updateProgressWindow))SetForegroundWindow(updateProgressWindow);
        return 0;
      }
      if(busy){MessageBoxW(hwnd,L"작업을 취소한 뒤 창을 닫아 주세요.",L"어린이zip",MB_OK);return 0;}
      if(checkingExitUpdate)return 0;
      if(!allowDirectClose&&preferences.checkUpdates){
        checkingExitUpdate=true;
        SetWindowTextW(statusText,kz::ui::english?L"Checking for updates before exit...":L"종료 전 최신 업데이트 확인 중...");
        startUpdateCheck(UpdateTrigger::Exit);
        return 0;
      }
      DestroyWindow(hwnd);
      return 0;
    }
    case WM_DESTROY:{
      updateCancelRequested.store(true);
      if(worker.joinable())worker.join();
      if(updateCheckThread.joinable())updateCheckThread.join();
      if(updateDownloadThread.joinable())updateDownloadThread.join();
      if(GetClipboardOwner()==window&&OpenClipboard(window)){EmptyClipboard();CloseClipboard();}
      for(const auto& root:clipboardRoots){std::error_code ec;kz::fs::remove_all(root,ec);}
      if(entryImages){ListView_SetImageList(list,nullptr,LVSIL_SMALL);TreeView_SetImageList(tree,nullptr,TVSIL_NORMAL);ImageList_Destroy(entryImages);entryImages=nullptr;}
      DeleteObject(font);DeleteObject(footerBrush);PostQuitMessage(0);return 0;
    }
  }
  return DefWindowProcW(hwnd,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
  Gdiplus::GdiplusStartupInput graphicsInput;ULONG_PTR graphicsToken=0;if(Gdiplus::GdiplusStartup(&graphicsToken,&graphicsInput,nullptr)!=Gdiplus::Ok)return 1;
  CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_LISTVIEW_CLASSES|ICC_PROGRESS_CLASS|ICC_TREEVIEW_CLASSES};InitCommonControlsEx(&cc);
  WNDCLASSW cls{};cls.style=CS_HREDRAW|CS_VREDRAW;cls.lpfnWndProc=procedure;cls.hInstance=instance;cls.lpszClassName=L"EoriniZipNative";
  cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));RegisterClassW(&cls);
  HWND main=CreateWindowW(cls.lpszClassName,L"어린이zip",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,840,620,nullptr,nullptr,instance,nullptr);
  ShowWindow(main,show);UpdateWindow(main);PostMessageW(main,Startup,0,0);
  ACCEL keys[]={{FVIRTKEY|FCONTROL,'I',ScanArchive},{FVIRTKEY|FCONTROL|FSHIFT,'M',EditComment},{FVIRTKEY,VK_F8,EditComment},{FVIRTKEY|FCONTROL,'C',CopyFiles},{FVIRTKEY|FCONTROL,'V',PasteFiles},{FVIRTKEY,VK_F2,RenameEntry},{FVIRTKEY,VK_INSERT,AddEntries},{FVIRTKEY,VK_DELETE,DeleteEntries},{FVIRTKEY|FCONTROL,'O',Open},{FVIRTKEY|FCONTROL,'N',CreateFiles},{FVIRTKEY|FCONTROL,'A',SelectAll},{FVIRTKEY|FCONTROL,'F',FindFile},{FVIRTKEY|FCONTROL,'T',Test},{FVIRTKEY|FCONTROL,'E',Extract},{FVIRTKEY|FCONTROL|FSHIFT,'E',ExtractSelected},{FVIRTKEY|FCONTROL,'W',Exit},{FVIRTKEY|FCONTROL|FSHIFT,'N',NewWindow},{FVIRTKEY,VK_F4,CloseArchive},{FVIRTKEY,VK_F6,Home},{FVIRTKEY,VK_F1,About},{FVIRTKEY,VK_F5,Preferences},{FVIRTKEY,VK_F7,ToggleTree}};
  HACCEL accelerators=CreateAcceleratorTableW(keys,static_cast<int>(std::size(keys)));
  MSG msg;while(GetMessageW(&msg,nullptr,0,0)>0){
    // Preserve ordinary editing shortcuts in the password field.
    if(progressWindow&&IsDialogMessageW(progressWindow,&msg))continue;
    if(updateProgressWindow&&IsDialogMessageW(updateProgressWindow,&msg))continue;
    bool editing=GetFocus()==password;
    if(msg.message==WM_KEYDOWN&&msg.wParam==VK_ESCAPE&&preferences.escape&&!editing){SendMessageW(main,WM_CLOSE,0,0);continue;}
    if((editing||!TranslateAcceleratorW(main,accelerators,&msg))&&!IsDialogMessageW(main,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
  }
  DestroyAcceleratorTable(accelerators);CoUninitialize();Gdiplus::GdiplusShutdown(graphicsToken);return 0;
}
