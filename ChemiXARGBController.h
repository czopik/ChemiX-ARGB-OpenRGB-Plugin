#pragma once

#include "HttpClient.h"
#include "RGBController.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <atomic>
#include <mutex>
#include <vector>

struct ChemiXZoneDefinition
{
    int id = -1;
    int gpio = -1;
    int led_count = 0;
    QString api_name;
    QString display_name;
};

class ChemiXARGBController : public RGBController
{
public:
    ChemiXARGBController(const QString& address, const QList<ChemiXZoneDefinition>& zone_definitions);
    ~ChemiXARGBController() override = default;

    static bool ReadState(const QString& address, QList<ChemiXZoneDefinition>& zones, QString& error);

    bool Probe();
    bool ReconnectAndRestore();
    bool IsOnline() const;
    QString LastError() const;
    QString Address() const;
    const QList<ChemiXZoneDefinition>& ZoneDefinitions() const;

    void SetupZones() override;
    void ResizeZone(int zone_index, int new_size) override;
    void DeviceUpdateLEDs() override;
    void UpdateZoneLEDs(int zone_index) override;
    void UpdateSingleLED(int led_index) override;
    void DeviceUpdateMode() override;

private:
    bool SendZoneFrame(int zone_index, bool force = false);
    bool PostFrame(int zone_index, const QByteArray& payload);
    QByteArray BuildFramePayload(int zone_index, bool black) const;
    void SetConnectionState(bool online, const QString& error = QString());
    int ZoneForLed(int led_index) const;

    QString address_;
    QList<ChemiXZoneDefinition> zone_definitions_;
    HttpClient http_;
    std::vector<QByteArray> last_payloads_;
    std::atomic<bool> online_{true};
    mutable std::mutex status_mutex_;
    QString last_error_;
};
