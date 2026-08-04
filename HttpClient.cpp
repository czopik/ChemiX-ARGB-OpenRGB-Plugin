#include "HttpClient.h"

#include <QThread>

namespace
{
constexpr int kResolveTimeoutMs = 1000;
constexpr int kConnectTimeoutMs = 1200;
constexpr int kSendTimeoutMs = 2000;
constexpr int kReceiveTimeoutMs = 2500;
constexpr int kMaxResponseBytes = 1024 * 1024;
}

HttpClient::HttpClient(const QString& address)
{
    QString error;
    if(!NormalizeAddress(address, address_, error))
    {
        return;
    }

    const QUrl url(address_);
    host_ = url.host();
    port_ = static_cast<INTERNET_PORT>(url.port(INTERNET_DEFAULT_HTTP_PORT));
    OpenHandles(error);
}

HttpClient::~HttpClient()
{
    std::lock_guard<std::mutex> lock(mutex_);
    CloseHandles();
}

bool HttpClient::NormalizeAddress(const QString& input, QString& normalized, QString& error)
{
    QString value = input.trimmed();
    if(value.isEmpty())
    {
        error = "Address is empty";
        return false;
    }

    if(!value.contains("://"))
    {
        value.prepend("http://");
    }

    QUrl url(value);
    if(!url.isValid() || url.host().isEmpty())
    {
        error = "Invalid controller address: " + input;
        return false;
    }
    if(url.scheme().compare("http", Qt::CaseInsensitive) != 0)
    {
        error = "Only plain HTTP is supported by the ESP8266 controller";
        return false;
    }

    normalized = "http://" + url.host();
    if(url.port(-1) > 0 && url.port(-1) != INTERNET_DEFAULT_HTTP_PORT)
    {
        normalized += ':' + QString::number(url.port());
    }
    return true;
}

bool HttpClient::IsValid() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return !host_.isEmpty() && session_ != nullptr && connection_ != nullptr;
}

QString HttpClient::BaseUrl() const
{
    return address_;
}

bool HttpClient::Get(const QString& path, QByteArray& response, int& status, QString& error)
{
    return Request(L"GET", path, QByteArray(), response, status, error);
}

bool HttpClient::PostJson(const QString& path, const QByteArray& body, QByteArray& response, int& status, QString& error)
{
    return Request(L"POST", path, body, response, status, error);
}

bool HttpClient::Request(const wchar_t* method, const QString& path, const QByteArray& body,
                         QByteArray& response, int& status, QString& error)
{
    std::lock_guard<std::mutex> lock(mutex_);

    if((session_ == nullptr || connection_ == nullptr) && !OpenHandles(error))
    {
        return false;
    }

    if(RequestOnce(method, path, body, response, status, error))
    {
        return true;
    }

    CloseHandles();
    QThread::msleep(100);
    if(!OpenHandles(error))
    {
        return false;
    }
    return RequestOnce(method, path, body, response, status, error);
}

bool HttpClient::OpenHandles(QString& error)
{
    if(host_.isEmpty())
    {
        error = "Controller address is invalid";
        return false;
    }

    session_ = WinHttpOpen(L"ChemiXARGBPlugin/1.0",
                           WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                           WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS,
                           0);
    if(session_ == nullptr)
    {
        error = WindowsError("WinHttpOpen", GetLastError());
        return false;
    }

    WinHttpSetTimeouts(session_, kResolveTimeoutMs, kConnectTimeoutMs,
                       kSendTimeoutMs, kReceiveTimeoutMs);

    connection_ = WinHttpConnect(session_, host_.toStdWString().c_str(), port_, 0);
    if(connection_ == nullptr)
    {
        error = WindowsError("WinHttpConnect", GetLastError());
        CloseHandles();
        return false;
    }
    return true;
}

void HttpClient::CloseHandles()
{
    if(connection_ != nullptr)
    {
        WinHttpCloseHandle(connection_);
        connection_ = nullptr;
    }
    if(session_ != nullptr)
    {
        WinHttpCloseHandle(session_);
        session_ = nullptr;
    }
}

bool HttpClient::RequestOnce(const wchar_t* method, const QString& path, const QByteArray& body,
                             QByteArray& response, int& status, QString& error)
{
    response.clear();
    status = 0;

    QString request_path = path.startsWith('/') ? path : '/' + path;
    HINTERNET request = WinHttpOpenRequest(connection_, method,
                                           request_path.toStdWString().c_str(),
                                           nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if(request == nullptr)
    {
        error = WindowsError("WinHttpOpenRequest", GetLastError());
        return false;
    }

    const bool is_post = (_wcsicmp(method, L"POST") == 0);
    const wchar_t* headers = is_post
        ? L"Content-Type: application/json\r\nAccept: application/json\r\n"
        : L"Accept: application/json\r\n";
    LPVOID payload = body.isEmpty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.constData());
    DWORD payload_size = static_cast<DWORD>(body.size());

    BOOL ok = WinHttpSendRequest(request, headers, static_cast<DWORD>(-1L),
                                 payload, payload_size, payload_size, 0);
    if(ok)
    {
        ok = WinHttpReceiveResponse(request, nullptr);
    }
    if(!ok)
    {
        error = WindowsError("HTTP request", GetLastError());
        WinHttpCloseHandle(request);
        return false;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    if(!WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &status_code, &status_size, WINHTTP_NO_HEADER_INDEX))
    {
        error = WindowsError("HTTP status", GetLastError());
        WinHttpCloseHandle(request);
        return false;
    }
    status = static_cast<int>(status_code);

    while(response.size() < kMaxResponseBytes)
    {
        DWORD available = 0;
        if(!WinHttpQueryDataAvailable(request, &available))
        {
            error = WindowsError("HTTP response", GetLastError());
            WinHttpCloseHandle(request);
            return false;
        }
        if(available == 0)
        {
            break;
        }

        const int old_size = response.size();
        const int to_read = qMin<int>(static_cast<int>(available), kMaxResponseBytes - old_size);
        response.resize(old_size + to_read);
        DWORD read = 0;
        if(!WinHttpReadData(request, response.data() + old_size, static_cast<DWORD>(to_read), &read))
        {
            response.resize(old_size);
            error = WindowsError("HTTP response read", GetLastError());
            WinHttpCloseHandle(request);
            return false;
        }
        response.resize(old_size + static_cast<int>(read));
        if(read == 0)
        {
            break;
        }
    }

    WinHttpCloseHandle(request);
    if(status < 200 || status >= 300)
    {
        error = QString("HTTP %1: %2").arg(status).arg(QString::fromUtf8(response).trimmed());
        return false;
    }
    return true;
}

QString HttpClient::WindowsError(const QString& operation, DWORD error_code)
{
    wchar_t* message = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    FormatMessageW(flags, nullptr, error_code, 0,
                   reinterpret_cast<wchar_t*>(&message), 0, nullptr);
    QString text = message ? QString::fromWCharArray(message).trimmed() : QString("error %1").arg(error_code);
    if(message)
    {
        LocalFree(message);
    }
    return operation + ": " + text;
}
