#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

#include <mutex>
#include <windows.h>
#include <winhttp.h>

class HttpClient
{
public:
    explicit HttpClient(const QString& address);
    ~HttpClient();

    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    bool IsValid() const;
    QString BaseUrl() const;

    bool Get(const QString& path, QByteArray& response, int& status, QString& error);
    bool PostJson(const QString& path, const QByteArray& body, QByteArray& response, int& status, QString& error);

    static bool NormalizeAddress(const QString& input, QString& normalized, QString& error);

private:
    bool Request(const wchar_t* method, const QString& path, const QByteArray& body,
                 QByteArray& response, int& status, QString& error);
    bool RequestOnce(const wchar_t* method, const QString& path, const QByteArray& body,
                     QByteArray& response, int& status, QString& error);
    bool OpenHandles(QString& error);
    void CloseHandles();
    static QString WindowsError(const QString& operation, DWORD error_code);

    QString address_;
    QString host_;
    INTERNET_PORT port_ = INTERNET_DEFAULT_HTTP_PORT;
    HINTERNET session_ = nullptr;
    HINTERNET connection_ = nullptr;
    mutable std::mutex mutex_;
};
