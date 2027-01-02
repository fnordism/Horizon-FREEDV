#include "../util/HorizonPalette.h"
#include "../util/GridSquare.h"
#include "QrzPanel.h"
#include "defines.h"
#include <wx/dcbuffer.h>
#include <wx/control.h>
#include "main.h"
#include "gui/dialogs/freedv_reporter.h"
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <algorithm>
#include <stdexcept>
#include <thread>
#include <wx/button.h>
#include <wx/dialog.h>
#include <wx/display.h>
#include <wx/statbmp.h>
#include <wx/intl.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>
#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#include <wincred.h>
#include <winhttp.h>
#include <wincodec.h>
#include <xmllite.h>
#include <shlwapi.h>
#include <memory>
#endif

namespace
{
struct Account
{
    wxString user;
    wxString password;
};
#ifdef __WXMSW__
constexpr const wchar_t* CredentialName = L"Horizon FREEDV/QRZ XML";
constexpr const wchar_t* LogbookCredential = L"Horizon FREEDV/QRZ Logbook";

Account ReadAccount(const wchar_t* target = CredentialName)
{
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(target, CRED_TYPE_GENERIC, 0, &credential))
        return {};
    Account account;
    account.user = credential->UserName;
    account.password = wxString::FromUTF8(reinterpret_cast<const char*>(credential->CredentialBlob),
        credential->CredentialBlobSize);
    CredFree(credential);
    return account;
}

bool SaveAccount(const Account& account, const wchar_t* target = CredentialName)
{
    std::string password = account.password.ToStdString(wxConvUTF8);
    if (password.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE)
        return false;
    CREDENTIALW entry{};
    entry.Type = CRED_TYPE_GENERIC;
    entry.TargetName = const_cast<wchar_t*>(target);
    entry.Persist = CRED_PERSIST_LOCAL_MACHINE;
    std::wstring user = account.user.ToStdWstring();
    entry.UserName = user.data();
    entry.CredentialBlob = reinterpret_cast<LPBYTE>(password.data());
    entry.CredentialBlobSize = static_cast<DWORD>(password.size());
    return CredWriteW(&entry, 0) != FALSE;
}
#else
Account ReadAccount() { return {}; }
#endif

std::string Encode(const wxString& value)
{
    auto input = value.ToStdString(wxConvUTF8);
    std::string result;
    const char* hex = "0123456789ABCDEF";
    for (unsigned char c : input)
    {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~')
            result += char(c);
        else
        {
            result += '%';
            result += hex[c >> 4];
            result += hex[c & 15];
        }
    }
    return result;
}

bool ValidCall(const wxString& call)
{
    return !call.empty() && call.size() <= 32 && std::all_of(call.begin(), call.end(), [](wxUniChar c) {
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-';
    });
}

#ifdef __WXMSW__
using HttpHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

struct QrzHttpStatus { DWORD code; };

bool ValidLogbookKey(const wxString& value)
{
    return value.length() <= 128 && std::all_of(value.begin(), value.end(), [](wxUniChar c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    });
}

std::string Request(const wxString& host, const wxString& path, std::string* body, size_t limit,
    int receiveTimeout = 4000)
{
    HttpHandle session(WinHttpOpen(L"HorizonFREEDV/" wxT(HORIZON_VERSION), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), 4000, 4000, 4000, receiveTimeout))
        throw std::runtime_error("http init");
    HttpHandle connection(WinHttpConnect(session.get(), host.wc_str(), INTERNET_DEFAULT_HTTPS_PORT, 0),
        WinHttpCloseHandle);
    if (!connection)
        throw std::runtime_error("http connect");
    HttpHandle request(WinHttpOpenRequest(connection.get(), body ? L"POST" : L"GET", path.wc_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
    DWORD bodySize = body ? static_cast<DWORD>(body->size()) : 0;
    if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable)) ||
        !WinHttpSendRequest(request.get(), body ? L"Content-Type: application/x-www-form-urlencoded\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS,
            body ? DWORD(-1) : 0, body ? body->data() : WINHTTP_NO_REQUEST_DATA, bodySize, bodySize, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr))
        throw std::runtime_error("http request");
    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error("http status");
    if (status != 200)
    {
        if (host == "logbook.qrz.com") throw QrzHttpStatus{status};
        throw std::runtime_error("http status");
    }
    std::string response;
    char chunk[8192];
    DWORD read = 0;
    do
    {
        if (!WinHttpReadData(request.get(), chunk, sizeof(chunk), &read) || response.size() + read > limit)
            throw std::runtime_error("http response");
        response.append(chunk, read);
    } while (read != 0);
    return response;
}

std::string Post(std::string body)
{
    return Request("xmldata.qrz.com", "/xml/current/", &body, 1024 * 1024);
}

template<typename T>
struct ReleaseCom
{
    void operator()(T* object) const { object->Release(); }
};

wxImage DecodePhoto(const std::string& encoded)
{
    struct ComApartment
    {
        HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    } apartment;
    if ((FAILED(apartment.result) && apartment.result != RPC_E_CHANGED_MODE) || encoded.empty())
        return {};
    std::unique_ptr<IStream, ReleaseCom<IStream>> stream(
        SHCreateMemStream(reinterpret_cast<const BYTE*>(encoded.data()), static_cast<UINT>(encoded.size())));
    IWICImagingFactory* factoryRaw = nullptr;
    if (!stream || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factoryRaw))))
        return {};
    std::unique_ptr<IWICImagingFactory, ReleaseCom<IWICImagingFactory>> factory(factoryRaw);
    IWICBitmapDecoder* decoderRaw = nullptr;
    if (FAILED(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoderRaw)))
        return {};
    std::unique_ptr<IWICBitmapDecoder, ReleaseCom<IWICBitmapDecoder>> decoder(decoderRaw);
    IWICBitmapFrameDecode* frameRaw = nullptr;
    if (FAILED(decoder->GetFrame(0, &frameRaw)))
        return {};
    std::unique_ptr<IWICBitmapFrameDecode, ReleaseCom<IWICBitmapFrameDecode>> frame(frameRaw);
    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || !width || !height ||
        width > 16000 || height > 16000 || uint64_t(width) * height > 64000000)
        return {};

    IWICBitmapSource* source = frame.get();
    std::unique_ptr<IWICBitmapScaler, ReleaseCom<IWICBitmapScaler>> scaler;
    if (std::max(width, height) > 1600)
    {
        const double scale = 1600.0 / std::max(width, height);
        width = std::max(1u, UINT(width * scale));
        height = std::max(1u, UINT(height * scale));
        IWICBitmapScaler* scalerRaw = nullptr;
        if (FAILED(factory->CreateBitmapScaler(&scalerRaw)))
            return {};
        scaler.reset(scalerRaw);
        if (FAILED(scaler->Initialize(frame.get(), width, height, WICBitmapInterpolationModeFant)))
            return {};
        source = scaler.get();
    }

    IWICFormatConverter* formatRaw = nullptr;
    if (FAILED(factory->CreateFormatConverter(&formatRaw)))
        return {};
    std::unique_ptr<IWICFormatConverter, ReleaseCom<IWICFormatConverter>> format(formatRaw);
    if (FAILED(format->Initialize(source, GUID_WICPixelFormat24bppRGB, WICBitmapDitherTypeNone,
        nullptr, 0, WICBitmapPaletteTypeCustom)))
        return {};
    wxImage result(int(width), int(height), false);
    if (!result.IsOk() || FAILED(format->CopyPixels(nullptr, width * 3, width * height * 3, result.GetData())))
        return {};
    return result;
}

std::string FetchPhotoBytes(wxString url)
{
    url.Trim().Trim(false);
    if (url.StartsWith("//"))
        url.Prepend("https:");
    // Only QRZ-hosted images are retrieved, using HTTPS and no credentials.
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
    parts.dwUserNameLength = parts.dwPasswordLength = DWORD(-1);
    if (!WinHttpCrackUrl(url.wc_str(), static_cast<DWORD>(url.length()), 0, &parts) ||
        parts.dwUserNameLength || parts.dwPasswordLength ||
        !((parts.nScheme == INTERNET_SCHEME_HTTPS && parts.nPort == INTERNET_DEFAULT_HTTPS_PORT) ||
          (parts.nScheme == INTERNET_SCHEME_HTTP && parts.nPort == INTERNET_DEFAULT_HTTP_PORT)))
        return {};
    wxString host(parts.lpszHostName, parts.dwHostNameLength);
    host.MakeLower();
    if (host != "qrz.com" && !host.EndsWith(".qrz.com"))
        return {};
    if (parts.dwUrlPathLength == 0)
        return {};
    wxString path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (path.Lower().Contains("nophoto") || path.Lower().Contains("noimage"))
        return {};
    if (parts.dwExtraInfoLength)
        path += wxString(parts.lpszExtraInfo, parts.dwExtraInfoLength).BeforeFirst('#');
    try { return Request(host, path, nullptr, 6 * 1024 * 1024); }
    catch (const std::runtime_error&) { return {}; }
}

std::map<wxString, wxString> Parse(const std::string& xml)
{
    std::unique_ptr<IStream, ReleaseCom<IStream>> stream(
        SHCreateMemStream(reinterpret_cast<const BYTE*>(xml.data()), static_cast<UINT>(xml.size())));
    IXmlReader* raw = nullptr;
    if (!stream || FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(&raw), nullptr)))
        throw std::runtime_error("xml init");
    std::unique_ptr<IXmlReader, ReleaseCom<IXmlReader>> reader(raw);
    if (FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
        FAILED(reader->SetInput(stream.get())))
        throw std::runtime_error("xml input");

    std::map<wxString, wxString> fields;
    wxString group, field;
    XmlNodeType type;
    bool root = false;
    HRESULT status;
    while ((status = reader->Read(&type)) == S_OK)
    {
        UINT depth = 0;
        reader->GetDepth(&depth);
        if (type == XmlNodeType_Element && depth <= 2)
        {
            const wchar_t* name = nullptr;
            reader->GetLocalName(&name, nullptr);
            wxString tag(name);
            if (depth == 0) root = tag == "QRZDatabase";
            if (depth == 1) group = tag;
            if (depth == 2) field = tag;
        }
        if ((type == XmlNodeType_Text || type == XmlNodeType_CDATA) && depth == 3 &&
            (group == "Session" || group == "Callsign"))
        {
            const wchar_t* value = nullptr;
            UINT length = 0;
            if (SUCCEEDED(reader->GetValue(&value, &length)))
                fields[group + "/" + field] += wxString(value, length);
        }
    }
    if (FAILED(status) || !root)
        throw std::runtime_error("xml response");
    return fields;
}
#endif
}

QrzPanel::QrzPanel(wxWindow* parent) : wxPanel(parent)
{
    SetName("main.qrzPanel");
    SetBackgroundColour(HorizonPalette::Card);
    SetForegroundColour(HorizonPalette::Text);
    auto frame = new wxBoxSizer(wxHORIZONTAL);
    accent_ = new wxPanel(this);
    accent_->SetBackgroundColour(HorizonPalette::Border);
    accent_->SetMinSize(FromDIP(wxSize(3, 1)));
    frame->Add(accent_, 0, wxEXPAND);
    auto outer = new wxBoxSizer(wxVERTICAL);
    auto heading = new wxBoxSizer(wxHORIZONTAL);
    auto title = new wxStaticText(this, wxID_ANY, _("QRZ Station"));
    title->SetForegroundColour(HorizonPalette::Selected);
    title->SetFont(title->GetFont().Bold());
    heading->Add(title, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
    auto account = new wxButton(this, wxID_ANY, _("QRZ account..."));
    account->SetName("main.qrzAccount");
    web_ = new wxButton(this, wxID_ANY, _("Open QRZ"));
    web_->Enable(false);
    heading->Add(account, 0, wxRIGHT, FromDIP(7));
    heading->Add(web_, 0);
    outer->Add(heading, 0, wxEXPAND | wxBOTTOM, FromDIP(7));

    auto content = new wxBoxSizer(wxHORIZONTAL);
    auto labels = new wxBoxSizer(wxVERTICAL);
    callLabel_ = new wxStaticText(this, wxID_ANY, _("Select a station"),
        wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
    callLabel_->SetName("main.qrzCallsign");
    callLabel_->SetToolTip(_("Click to copy the callsign."));
    callLabel_->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) {
        if (call_.empty() || !wxTheClipboard->Open()) return;
        wxTheClipboard->SetData(new wxTextDataObject(call_));
        wxTheClipboard->Close();
        if (wxGetApp().frame) wxGetApp().frame->SetStatusText(_("Callsign copied."));
    });
    auto callFont = callLabel_->GetFont().Bold();
    callFont.SetPointSize(callFont.GetPointSize() + 13);
    callLabel_->SetFont(callFont);
    callLabel_->SetMinSize(wxSize(FromDIP(160), std::max(callLabel_->GetCharHeight(), FromDIP(31))));
    callLabel_->SetForegroundColour(HorizonPalette::Text);
    labels->Add(callLabel_, 0, wxEXPAND | wxBOTTOM, FromDIP(4));

    operatorLabel_ = new wxStaticText(this, wxID_ANY, wxEmptyString,
        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    operatorLabel_->SetName("main.qrzOperator");
    operatorLabel_->SetForegroundColour(HorizonPalette::Text);
    operatorLabel_->SetFont(operatorLabel_->GetFont().Bold().Larger());
    operatorLabel_->Hide();
    labels->Add(operatorLabel_, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
    details_ = new wxStaticText(this, wxID_ANY, wxEmptyString);
    details_->SetName("main.qrzDetails");
    details_->SetForegroundColour(HorizonPalette::Text);
    details_->SetFont(details_->GetFont().Larger());
    labels->Add(details_, 0, wxEXPAND);
    stationLabel_ = new wxStaticText(this, wxID_ANY, _("FreeDV Reporter"),
        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    stationLabel_->SetName("main.qrzStation");
    stationLabel_->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) {
        if ((GridSquare::IsValid(stationGrid_) || GridSquare::IsValid(profileGrid_)) && wxGetApp().frame)
            wxGetApp().frame->ShowQrzRegion();
    });
    stationLabel_->SetForegroundColour(HorizonPalette::Muted);
    stationLabel_->SetFont(stationLabel_->GetFont().Bold());
    labels->Add(stationLabel_, 0, wxEXPAND | wxTOP, FromDIP(7));
    content->Add(labels, 1, wxEXPAND | wxRIGHT, FromDIP(16));

    photoWell_ = new wxPanel(this);
    photoWell_->SetBackgroundColour(HorizonPalette::Well);
    photoWell_->SetMinSize(FromDIP(wxSize(166, 120)));
    auto photoSizer = new wxBoxSizer(wxVERTICAL);
    photoButton_ = new wxButton(photoWell_, wxID_ANY, wxEmptyString,
        wxDefaultPosition, FromDIP(wxSize(166, 120)), wxBORDER_NONE);
    photoButton_->SetName("main.qrzPhoto");
    photoButton_->SetToolTip(_("Click to enlarge the QRZ profile photo."));
    photoButton_->Enable(false);
    photoButton_->Hide();
    photoPlaceholder_ = new wxStaticText(photoWell_, wxID_ANY, _("QRZ"),
        wxDefaultPosition, FromDIP(wxSize(130, -1)), wxALIGN_CENTER | wxST_ELLIPSIZE_END);
    photoPlaceholder_->SetName("main.qrzPhotoPlaceholder");
    photoPlaceholder_->SetForegroundColour(HorizonPalette::Selected);
    auto placeholderFont = photoPlaceholder_->GetFont().Bold();
    placeholderFont.SetPointSize(placeholderFont.GetPointSize() + 5);
    photoPlaceholder_->SetFont(placeholderFont);
    photoPlaceholder_->SetToolTip(_("No QRZ photo is available for this station."));
    photoSizer->Add(photoButton_, 1, wxEXPAND);
    photoSizer->AddStretchSpacer();
    photoSizer->Add(photoPlaceholder_, 0, wxALIGN_CENTER_HORIZONTAL);
    photoSizer->AddStretchSpacer();
    photoWell_->SetSizer(photoSizer);
    content->Add(photoWell_, 0, wxALIGN_CENTER_VERTICAL);
    outer->Add(content, 1, wxEXPAND);
    frame->Add(outer, 1, wxEXPAND | wxALL, FromDIP(10));
    frame->SetMinSize(FromDIP(wxSize(-1, 166)));
    photoButton_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EnlargePhoto(); });
    SetSizer(frame);
    Bind(wxEVT_TIMER, &QrzPanel::Poll, this, timer_.GetId());
    Bind(wxEVT_TIMER, &QrzPanel::PollLogbook, this, bookTimer_.GetId());
    account->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ShowAccountSettings(); });
    web_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (ValidCall(call_))
            wxLaunchDefaultBrowser("https://www.qrz.com/db/" + wxString::FromUTF8(Encode(call_)));
    });
}

void QrzPanel::ShowAccountSettings()
{
#ifdef __WXMSW__
    auto account = ReadAccount();
    const auto savedKey = ReadAccount(LogbookCredential).password;
    wxDialog dialog(this, wxID_ANY, _("QRZ account"));
    auto outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(new wxStaticText(&dialog, wxID_ANY, _("XML profile access and QRZ Logbook statistics use separate credentials.")),
        0, wxALL, FromDIP(10));
    auto fields = new wxFlexGridSizer(2, FromDIP(6), FromDIP(10));
    fields->AddGrowableCol(1);
    auto user = new wxTextCtrl(&dialog, wxID_ANY, account.user);
    user->SetName("qrz.username");
    auto password = new wxTextCtrl(&dialog, wxID_ANY, account.password, wxDefaultPosition, wxDefaultSize, wxTE_PASSWORD);
    password->SetName("qrz.password");
    fields->Add(new wxStaticText(&dialog, wxID_ANY, _("Username")), 0, wxALIGN_CENTER_VERTICAL);
    fields->Add(user, 1, wxEXPAND);
    fields->Add(new wxStaticText(&dialog, wxID_ANY, _("Password")), 0, wxALIGN_CENTER_VERTICAL);
    fields->Add(password, 1, wxEXPAND);
    auto* key = new wxTextCtrl(&dialog, wxID_ANY, savedKey, wxDefaultPosition, wxDefaultSize, wxTE_PASSWORD);
    key->SetName("qrz.logbookApiKey");
    key->SetMinSize(FromDIP(wxSize(200, -1)));
    fields->Add(new wxStaticText(&dialog, wxID_ANY, _("Logbook API key")), 0, wxALIGN_CENTER_VERTICAL);
    fields->Add(key, 1, wxEXPAND);
    outer->Add(fields, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(10));
    auto* test = new wxButton(&dialog, wxID_ANY, _("Test logbook key"));
    auto* testStatus = new wxStaticText(&dialog, wxID_ANY, " ", wxDefaultPosition,
        wxDefaultSize, wxST_NO_AUTORESIZE);
    auto* testRow = new wxBoxSizer(wxHORIZONTAL);
    testRow->Add(test, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
    testRow->Add(testStatus, 1, wxALIGN_CENTER_VERTICAL);
    outer->Add(testRow, 0, wxEXPAND | wxALL, FromDIP(10));
    std::future<wxString> pendingTest;
    wxString testedKey;
    wxTimer testTimer(&dialog);
    dialog.Bind(wxEVT_TIMER, [&](wxTimerEvent&) {
        if (!pendingTest.valid() || pendingTest.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            return;
        testTimer.Stop();
        wxString result;
        try { result = pendingTest.get(); }
        catch (...) { result = _("Could not contact QRZ."); }
        if (testedKey == key->GetValue().Trim().Trim(false)) testStatus->SetLabel(result);
        else testStatus->SetLabel(_("Key changed. Test again."));
        testedKey.clear();
        test->Enable();
    }, testTimer.GetId());
    key->Bind(wxEVT_TEXT, [testStatus](wxCommandEvent& event) {
        testStatus->SetLabel(" ");
        event.Skip();
    });
    test->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
        const auto secret = key->GetValue().Trim().Trim(false);
        if (secret.empty() || !ValidLogbookKey(secret))
        {
            testStatus->SetLabel(_("Enter a valid Logbook API key."));
            return;
        }
        std::packaged_task<wxString()> request([secret]() -> wxString {
            auto body = "ACTION=STATUS&KEY=" + secret.ToStdString();
            try
            {
                const auto response = Request("logbook.qrz.com", "/api", &body, 64 * 1024);
                switch (QrzFreeDvLog::ReadKeyStatus(response))
                {
                    case QrzFreeDvLog::KeyStatus::Accepted: return _("QRZ accepted the key.");
                    case QrzFreeDvLog::KeyStatus::Rejected: return _("QRZ rejected the key.");
                    default: return _("Unexpected response from QRZ.");
                }
            }
            catch (const QrzHttpStatus& error)
            {
                if (error.code == 401 || error.code == 403) return _("QRZ denied access.");
                return wxString::Format(_("QRZ returned HTTP %lu."), static_cast<unsigned long>(error.code));
            }
        });
        try
        {
            pendingTest = request.get_future();
            std::thread(std::move(request)).detach();
        }
        catch (const std::exception&)
        {
            pendingTest = {};
            testStatus->SetLabel(_("Could not start the test."));
            return;
        }
        testedKey = secret;
        test->Disable();
        testStatus->SetLabel(_("Checking QRZ..."));
        testTimer.Start(100);
    });
    auto buttons = new wxBoxSizer(wxHORIZONTAL);
    auto remove = new wxButton(&dialog, wxID_ANY, _("Remove credentials"));
    remove->Enable(!account.user.empty() || !savedKey.empty());
    auto* sync = new wxButton(&dialog, wxID_ANY, _("Save and sync logbook"));
    buttons->Add(remove, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
    buttons->Add(sync, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
    buttons->Add(dialog.CreateStdDialogButtonSizer(wxOK | wxCANCEL), 1, wxEXPAND);
    outer->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(10));
    dialog.SetSizerAndFit(outer);
    dialog.CentreOnParent();
    remove->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
        if (!CredDeleteW(CredentialName, CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND)
        {
            wxMessageBox(_("Windows could not remove the QRZ credentials."), _("QRZ account"), wxOK | wxICON_ERROR, &dialog);
            return;
        }
        if (!CredDeleteW(LogbookCredential, CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND)
        {
            wxMessageBox(_("Windows could not remove the logbook key."), _("QRZ account"), wxOK | wxICON_ERROR, &dialog);
            return;
        }
        dialog.EndModal(wxID_APPLY);
    });
    auto save = [&](wxCommandEvent&) {
        auto name = user->GetValue().Trim().Trim(false);
        const auto secret = key->GetValue().Trim().Trim(false);
        if (name.empty() != password->GetValue().empty())
        {
            wxMessageBox(_("Enter both XML credentials, or leave both empty for logbook-only access."),
                _("QRZ account"), wxOK | wxICON_INFORMATION, &dialog);
            return;
        }
        if (!ValidLogbookKey(secret))
        {
            wxMessageBox(_("Check the QRZ Logbook API key."), _("QRZ account"), wxOK | wxICON_INFORMATION, &dialog);
            return;
        }
        const bool bookSaved = secret.empty()
            ? (CredDeleteW(LogbookCredential, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND)
            : SaveAccount({wxString("QRZ Logbook"), secret}, LogbookCredential);
        if ((!name.empty() && !SaveAccount({name, password->GetValue()})) || !bookSaved)
        {
            wxMessageBox(_("Windows could not save the QRZ credentials."), _("QRZ account"), wxOK | wxICON_ERROR, &dialog);
            return;
        }
        dialog.EndModal(wxID_OK);
    };
    dialog.Bind(wxEVT_BUTTON, save, wxID_OK);
    sync->Bind(wxEVT_BUTTON, save);
    const auto result = dialog.ShowModal();
    testTimer.Stop();
    if (result != wxID_CANCEL)
    {
        session_.clear();
        profileCache_.clear();
        ++revision_;
        if (ValidCall(call_)) Lookup();
        ++bookRevision_;
        LookupLogbook();
    }
#else
    wxMessageBox(_("Integrated QRZ sign-in is available in the Windows version."), _("QRZ account"), wxOK, this);
#endif
}

void QrzPanel::SetLogbookUpdate(LogbookUpdate update)
{
    updateLogbook_ = std::move(update);
    LookupLogbook();
}

void QrzPanel::LookupLogbook()
{
    if (!updateLogbook_) return;
#ifdef __WXMSW__
    const auto key = ReadAccount(LogbookCredential).password;
    if (key.empty())
    {
        updateLogbook_(call_, _("Set the Logbook API key"), {});
        return;
    }
    if (!ValidCall(call_))
    {
        updateLogbook_(wxEmptyString, _("Select a station"), {});
        return;
    }
    updateLogbook_(call_, _("Reading QRZ..."), {});
    if (bookPending_.valid()) return;

    bookRunningRevision_ = bookRevision_;
    std::packaged_task<LogbookResult()> request([key, call = call_]() { return FetchLogbook(key, call); });
    bookPending_ = request.get_future();
    std::thread(std::move(request)).detach();
    bookTimer_.Start(150);
#else
    updateLogbook_(call_, _("QRZ Logbook requires Windows"), {});
#endif
}

void QrzPanel::PollLogbook(wxTimerEvent&)
{
    if (!bookPending_.valid() || bookPending_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
        return;
    bookTimer_.Stop();
    LogbookResult result;
    try { result = bookPending_.get(); }
    catch (const std::exception&) { result.status = _("QRZ connection failed"); }
    if (bookRunningRevision_ != bookRevision_)
    {
        LookupLogbook();
        return;
    }
    if (updateLogbook_)
        updateLogbook_(call_, result.status, result.counts);
}

QrzPanel::LogbookResult QrzPanel::FetchLogbook(const wxString& key, const wxString& call)
{
#ifdef __WXMSW__
    QrzFreeDvLog::Error error;
    try
    {
        const auto counts = QrzFreeDvLog::ReadContact(call.ToStdString(), [&key, &call](uint64_t cursor, unsigned limit) {
            const auto options = wxString::Format("CALL:%s,MAX:%u,AFTERLOGID:%llu,TYPE:ADIF",
                call, limit, static_cast<unsigned long long>(cursor));
            auto body = "KEY=" + Encode(key) + "&ACTION=FETCH&OPTION=" + Encode(options);
            return Request("logbook.qrz.com", "/api", &body, 4 * 1024 * 1024, 16000);
        }, &error);
        if (counts)
        {
            const bool worked = std::any_of(counts->begin(), counts->end(), [](const auto& band) { return band.worked > 0; });
            return {*counts, worked ? _("Worked / confirmed") : _("No FreeDV QSO in this logbook")};
        }
        if (error == QrzFreeDvLog::Error::Access)
            return {{}, _("QRZ access refused. Check the Logbook API key and QRZ subscription.")};
        if (error == QrzFreeDvLog::Error::Rejected)
            return {{}, _("QRZ refused the logbook request.")};
        return {{}, _("Unreadable or incomplete QRZ response.")};
    }
    catch (const QrzHttpStatus& status)
    {
        if (status.code == 401 || status.code == 403)
            return {{}, _("QRZ access refused. Check the Logbook API key and QRZ subscription.")};
        if (status.code == 429)
            return {{}, _("QRZ rate limit. Try again later.")};
        return {{}, wxString::Format(_("QRZ server error (HTTP %lu)."), static_cast<unsigned long>(status.code))};
    }
    catch (const std::exception&)
    {
        return {{}, _("QRZ connection failed. Check the network and try again.")};
    }
#else
    (void)key; (void)call;
#endif
    return {};
}

wxString QrzPanel::NameFor(const wxString& callsign) const
{
    if (callsign.empty() || call_.CmpNoCase(callsign) != 0 || !operatorLabel_->IsShown())
        return {};
    return operatorLabel_->GetLabelText();
}

void QrzPanel::SetSelectionVisible(bool selected)
{
    accent_->SetBackgroundColour(selected ? HorizonPalette::Selected : HorizonPalette::Border);
    accent_->Refresh();
}

void QrzPanel::SelectStation(const wxString& call, const wxString& grid, uint64_t frequency,
    const wxString& homeGrid, bool metric)
{
    auto normalized = call.Upper();
    if (!ValidCall(normalized))
        return;
    callLabel_->SetLabelText(normalized);
    callLabel_->SetForegroundColour(HorizonPalette::PttAmber);
    callLabel_->Refresh();
    SetSelectionVisible(true);
    if (call_ != normalized)
        profileGrid_.clear();
    stationGrid_ = grid;
    homeGrid_ = homeGrid;
    frequency_ = frequency;
    metric_ = metric;
    UpdateStationDetails();
    web_->Enable();
    if (call_ == normalized)
    {
        Layout();
        return;
    }
    call_ = normalized;
    ++revision_;
    ++bookRevision_;
    Lookup();
    LookupLogbook();
}

void QrzPanel::UpdateStationDetails()
{
    const auto& grid = GridSquare::IsValid(stationGrid_) ? stationGrid_ : profileGrid_;
    wxString metadata;
    const auto append = [&metadata](const wxString& part) {
        if (!metadata.empty()) metadata += wxS("  \u00B7  ");
        metadata += part;
    };
    if (GridSquare::IsValid(grid))
    {
        append(grid.Upper());
        if (GridSquare::IsValid(homeGrid_))
        {
            const double km = GridSquare::DistanceInKm(homeGrid_, grid);
            append(metric_ ? wxString::Format(_("%.0f km"), km)
                           : wxString::Format(_("%.0f mi"), km * 0.621371));
            append(GridSquare::FormatBearing(GridSquare::BearingInDegrees(homeGrid_, grid)));
        }
    }
    if (frequency_ > 0)
        append(wxString::Format("%.4f MHz", frequency_ / 1e6));
    stationLabel_->SetLabelText(metadata.empty() ? _("FreeDV Reporter") : metadata);
    stationLabel_->SetToolTip(stationLabel_->GetLabelText() + "\n" + _("Click to show the station region."));
}

void QrzPanel::Lookup()
{
    SetPhoto(wxImage());
    operatorLabel_->Hide();
    details_->UnsetToolTip();
    auto account = ReadAccount();
    if (account.user.empty() || account.password.empty())
    {
        details_->SetLabelText(_("Add your QRZ credentials in Settings to load the station profile."));
        Layout();
        return;
    }
    auto cached = profileCache_.find(call_);
    if (cached != profileCache_.end() &&
        wxDateTime::Now() - cached->second.fetched < wxTimeSpan::Minutes(15))
    {
        ShowResult(cached->second.result);
        details_->SetToolTip(_("QRZ updated") + "  " + cached->second.fetched.ToUTC().Format("%Y-%m-%d %H:%M UTC"));
        return;
    }
    details_->SetLabelText(_("Loading QRZ profile..."));
    Layout();
    if (pending_.valid())
        return;
    auto call = call_;
    auto session = session_;
    std::promise<Result> promise;
    pending_ = promise.get_future();
    runningRevision_ = revision_;
    try
    {
        std::thread([account = std::move(account), call, session, promise = std::move(promise)]() mutable {
            try { promise.set_value(Fetch(account.user, account.password, session, call)); }
            catch (...) { promise.set_exception(std::current_exception()); }
        }).detach();
        timer_.Start(150);
    }
    catch (...)
    {
        pending_ = {};
        details_->SetLabelText(_("Unable to start the QRZ lookup."));
        Layout();
    }
}

void QrzPanel::Poll(wxTimerEvent&)
{
    if (pending_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    timer_.Stop();
    Result result;
    try { result = pending_.get(); }
    catch (...) { result.error = _("QRZ is unavailable. Check the connection and try again."); }
    if (runningRevision_ != revision_)
    {
        Lookup();
        return;
    }
    session_ = result.session;
    const auto station = result.fields.find("Callsign/call");
    if (result.error.empty() && station != result.fields.end() && !station->second.empty())
    {
        if (profileCache_.size() >= 12)
        {
            auto oldest = std::min_element(profileCache_.begin(), profileCache_.end(),
                [](const auto& lhs, const auto& rhs) { return lhs.second.fetched < rhs.second.fetched; });
            profileCache_.erase(oldest);
        }
        auto profile = result;
        profile.session.clear();
        std::erase_if(profile.fields, [](const auto& field) { return !field.first.StartsWith("Callsign/"); });
        const auto now = wxDateTime::Now();
        profileCache_.insert_or_assign(call_, CachedProfile{std::move(profile), now});
        details_->SetToolTip(_("QRZ updated") + "  " + now.ToUTC().Format("%Y-%m-%d %H:%M UTC"));
    }
    else if (auto cached = profileCache_.find(call_); cached != profileCache_.end())
    {
        ShowResult(cached->second.result);
        details_->SetToolTip(_("Stored QRZ profile") + "  " +
            cached->second.fetched.ToUTC().Format("%Y-%m-%d %H:%M UTC") + "\n" + result.error);
        return;
    }
    ShowResult(result);
}

QrzPanel::Result QrzPanel::Fetch(const wxString& user, const wxString& password,
    const wxString& currentSession, const wxString& call)
{
#ifdef __WXMSW__
    Result result;
    result.session = currentSession;
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        if (result.session.empty())
        {
            auto login = Parse(Post("username=" + Encode(user) + "&password=" + Encode(password) +
                "&agent=Horizon%20FREEDV%2F3.0"));
            result.session = login["Session/Key"];
            if (result.session.empty())
            {
                result.error = _("QRZ sign-in failed. Check your username, password and XML access.");
                return result;
            }
        }
        result.fields = Parse(Post("s=" + Encode(result.session) + "&callsign=" + Encode(call)));
        if (!result.fields["Callsign/call"].empty())
        {
            auto url = result.fields["Callsign/image"];
            if (!url.empty())
                result.photo = DecodePhotoBytes(FetchPhotoBytes(url));
            return result;
        }
        auto error = result.fields["Session/Error"].Lower();
        if (attempt == 0 && !error.Contains("not found") && result.fields["Session/Key"].empty())
        {
            result.session.clear();
            continue;
        }
        result.error = error.Contains("not found")
            ? _("Callsign not found on QRZ.")
            : _("QRZ returned no profile. Check your XML Logbook Data access.");
        return result;
    }
    return result;
#else
    (void)user; (void)password; (void)currentSession; (void)call;
    return {};
#endif
}

wxImage QrzPanel::DecodePhotoBytes(const std::string& bytes)
{
#ifdef __WXMSW__
    return DecodePhoto(bytes);
#else
    (void)bytes;
    return {};
#endif
}

void QrzPanel::ShowResult(const Result& result)
{
    SetPhoto(result.photo);
    if (!result.error.empty())
        details_->SetLabelText(result.error);
    else
    {
        auto field = [&](const char* key) {
            auto entry = result.fields.find("Callsign/" + wxString::FromAscii(key));
            if (entry == result.fields.end()) return wxString();
            wxString value = entry->second.Left(85);
            value.Replace("\r", " ");
            value.Replace("\n", " ");
            return value.Trim().Trim(false);
        };
        auto name = (field("fname") + " " + field("name")).Trim().Trim(false);
        operatorLabel_->SetLabelText(name);
        operatorLabel_->Show(!name.empty());
        auto place = field("addr2");
        auto country = field("country");
        if (!country.empty()) place += (place.empty() ? "" : ", ") + country;
        profileGrid_ = field("grid");
        UpdateStationDetails();
        details_->SetLabelText(place);
    }
    Layout();
}

namespace
{
wxBitmap PhotoBitmap(const wxImage& image, wxSize bounds)
{
    auto scale = std::min(bounds.x / double(image.GetWidth()), bounds.y / double(image.GetHeight()));
    return wxBitmap(image.Scale(std::max(1, int(image.GetWidth() * scale)),
        std::max(1, int(image.GetHeight() * scale)), wxIMAGE_QUALITY_HIGH));
}
}

void QrzPanel::SetPhoto(const wxImage& image)
{
    photo_ = image;
    const bool hasPhoto = photo_.IsOk();
    photoButton_->SetBitmap(hasPhoto ? PhotoBitmap(photo_, FromDIP(wxSize(158, 112))) : wxNullBitmap);
    photoButton_->Enable(hasPhoto);
    photoPlaceholder_->SetLabelText(call_.empty() ? _("QRZ") : call_);
    auto layout = photoWell_->GetSizer();
    layout->Show(size_t(1), !hasPhoto);
    layout->Show(size_t(3), !hasPhoto);
    photoButton_->Show(hasPhoto);
    photoPlaceholder_->Show(!hasPhoto);
    photoWell_->Layout();
}

void QrzPanel::EnlargePhoto()
{
    if (!photo_.IsOk())
        return;
    wxDialog dialog(this, wxID_ANY, _("QRZ photo") + " - " + call_);
    dialog.SetName("qrz.enlargedPhoto");
    auto* sizer = new wxBoxSizer(wxVERTICAL);
    auto display = wxDisplay::GetFromWindow(this);
    auto area = wxDisplay(display == wxNOT_FOUND ? 0 : unsigned(display)).GetClientArea().GetSize();
    auto bitmap = PhotoBitmap(photo_, wxSize(area.x * 4 / 5, area.y * 3 / 4));
    sizer->Add(new wxStaticBitmap(&dialog, wxID_ANY, bitmap), 0, wxALIGN_CENTER | wxALL, FromDIP(12));
    sizer->Add(dialog.CreateStdDialogButtonSizer(wxOK), 0, wxALIGN_CENTER | wxBOTTOM, FromDIP(12));
    dialog.SetSizerAndFit(sizer);
    dialog.CentreOnParent();
    dialog.ShowModal();
}

QrzLogbookStats::QrzLogbookStats(wxWindow* parent) : wxPanel(parent)
{
    SetName("main.qrzFreeDvStats");
    SetLabel(_("FreeDV Logbook"));
    SetToolTip(_("W: Worked. C: Confirmed. Scroll to see more bands."));
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &QrzLogbookStats::Paint, this);
    Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& event) {
        firstBand_ = std::clamp(firstBand_ - (event.GetWheelRotation() > 0 ? 3 : -3),
            0, static_cast<int>(counts_.size()) - 1);
        Refresh(false);
    });
}

void QrzLogbookStats::SetStatistics(wxString call, wxString, const QrzFreeDvLog::Counts& counts)
{
    call_ = std::move(call);
    counts_ = counts;
    Refresh(false);
}

void QrzLogbookStats::Paint(wxPaintEvent&)
{
    using namespace HorizonPalette;
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(Card));
    dc.Clear();
    const auto size = GetClientSize();
    const int inset = FromDIP(5);
    const int column = std::max(FromDIP(28), (size.x - 2 * inset) / 4);
    const int workedX = size.x - inset - column * 3 / 2;
    const int confirmedX = size.x - inset - column / 2;
    auto centered = [&](const wxString& value, int x, int y, const wxColour& colour) {
        dc.SetTextForeground(colour);
        dc.DrawText(value, x - dc.GetTextExtent(value).x / 2, y);
    };
    dc.SetFont(GetFont().Bold());
    const auto callWidth = call_.empty() ? 0 : std::min(size.x / 2, dc.GetTextExtent(call_).x + inset);
    dc.SetTextForeground(Selected);
    if (callWidth > 0)
    {
        const auto call = wxControl::Ellipsize(call_, dc, wxELLIPSIZE_END, std::max(1, callWidth - inset));
        dc.DrawText(call, size.x - inset - dc.GetTextExtent(call).x, inset);
    }
    dc.SetFont(GetFont());
    dc.SetTextForeground(Muted);
    dc.DrawText(wxControl::Ellipsize(_("FreeDV Logbook"), dc, wxELLIPSIZE_END,
        std::max(1, size.x - 2 * inset - callWidth)), inset, inset);
    const int heading = dc.GetCharHeight() + 2 * inset;
    dc.DrawText(_("Band"), 2 * inset, heading);
    dc.SetFont(GetFont().Bold());
    centered("W", workedX, heading, Waiting);
    centered("C", confirmedX, heading, Selected);
    dc.SetFont(GetFont());
    const int start = heading + dc.GetCharHeight() + FromDIP(3);
    const int height = std::clamp((size.y - start - inset) / int(counts_.size()),
        dc.GetCharHeight(), std::max(dc.GetCharHeight(), FromDIP(21)));
    const int rows = std::clamp((size.y - start - inset) / height, 0, static_cast<int>(counts_.size()));
    const int first = std::min(firstBand_, static_cast<int>(counts_.size()) - rows);
    dc.SetPen(*wxTRANSPARENT_PEN);
    for (int row = 0; row < rows; ++row)
    {
        const auto i = static_cast<size_t>(first + row);
        const auto count = counts_[i];
        const int y = start + row * height;
        dc.SetBrush(wxBrush(row % 2 ? Card : Well));
        dc.DrawRectangle(inset, y, std::max(1, size.x - 2 * inset), height);
        dc.SetTextForeground(Text);
        const auto band = QrzFreeDvLog::Bands[i] == "3CM" ? wxString("QO-100")
            : wxString::FromAscii(QrzFreeDvLog::Bands[i].data()).Lower();
        dc.DrawText(band, 2 * inset, y);
        if (count.worked)
            centered(wxControl::Ellipsize(wxString::Format("%u", count.worked), dc, wxELLIPSIZE_END, column), workedX, y, Waiting);
        if (count.confirmed)
            centered(wxControl::Ellipsize(wxString::Format("%u", count.confirmed), dc, wxELLIPSIZE_END, column), confirmedX, y, Selected);
    }
}
