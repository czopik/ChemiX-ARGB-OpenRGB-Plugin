#include "ChemiXARGBController.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace
{
constexpr int kExpectedZoneCount = 5;

QString DisplayNameForGpio(int gpio, const QString& api_name)
{
    switch(gpio)
    {
        case 0:  return "Front top";
        case 4:  return "Case top";
        case 2:  return "Front bottom";
        case 14: return "Case rear";
        case 12: return "TopStrip";
        default: return api_name.isEmpty() ? QString("GPIO %1").arg(gpio) : api_name;
    }
}

int ZoneOrder(int gpio)
{
    switch(gpio)
    {
        case 0:  return 0;
        case 4:  return 1;
        case 2:  return 2;
        case 14: return 3;
        case 12: return 4;
        default: return 1000 + gpio;
    }
}
}

ChemiXARGBController::ChemiXARGBController(const QString& address,
                                           const QList<ChemiXZoneDefinition>& zone_definitions)
    : address_(address), zone_definitions_(zone_definitions), http_(address)
{
    name = "ChemiX ARGB Fan Controller";
    vendor = "ChemiX";
    description = "ESP8266 network ARGB controller (HTTP /api/frame)";
    version = "HTTP API v1";
    serial = address.toStdString();
    location = (address + "/api/state").toStdString();
    type = DEVICE_TYPE_LEDSTRIP;
    flags = CONTROLLER_FLAG_LOCAL | CONTROLLER_FLAG_RESET_BEFORE_UPDATE;

    mode direct_mode;
    direct_mode.name = "Direct";
    direct_mode.value = 0;
    direct_mode.flags = MODE_FLAG_HAS_PER_LED_COLOR | MODE_FLAG_HAS_BRIGHTNESS;
    direct_mode.color_mode = MODE_COLORS_PER_LED;
    direct_mode.brightness_min = 0;
    direct_mode.brightness_max = 255;
    direct_mode.brightness = 255;
    modes.push_back(direct_mode);

    mode off_mode;
    off_mode.name = "Off";
    off_mode.value = 1;
    off_mode.flags = 0;
    off_mode.color_mode = MODE_COLORS_NONE;
    modes.push_back(off_mode);

    active_mode = 0;
    SetupZones();
    SetupColors();
    last_payloads_.resize(zone_definitions_.size());
}

bool ChemiXARGBController::ReadState(const QString& address,
                                     QList<ChemiXZoneDefinition>& zones,
                                     QString& error)
{
    zones.clear();
    HttpClient http(address);
    if(!http.IsValid())
    {
        error = "Cannot initialize HTTP client for " + address;
        return false;
    }

    QByteArray response;
    int status = 0;
    if(!http.Get("/api/state", response, status, error))
    {
        return false;
    }

    QJsonParseError parse_error;
    const QJsonDocument document = QJsonDocument::fromJson(response, &parse_error);
    if(parse_error.error != QJsonParseError::NoError || !document.isObject())
    {
        error = "Invalid JSON from /api/state: " + parse_error.errorString();
        return false;
    }

    const QJsonArray api_zones = document.object().value("zones").toArray();
    for(const QJsonValue& value : api_zones)
    {
        if(!value.isObject())
        {
            continue;
        }
        const QJsonObject object = value.toObject();
        ChemiXZoneDefinition zone;
        zone.id = object.value("id").toInt(-1);
        zone.gpio = object.value("gpio").toInt(-1);
        zone.led_count = object.value("leds").toInt(0);
        zone.api_name = object.value("name").toString();
        zone.display_name = DisplayNameForGpio(zone.gpio, zone.api_name);

        if(zone.id >= 0 && zone.gpio >= 0 && zone.led_count > 0)
        {
            zones.push_back(zone);
        }
    }

    std::sort(zones.begin(), zones.end(), [](const ChemiXZoneDefinition& left,
                                             const ChemiXZoneDefinition& right)
    {
        return ZoneOrder(left.gpio) < ZoneOrder(right.gpio);
    });

    const int expected_gpios[] = {0, 4, 2, 14, 12};
    for(int gpio : expected_gpios)
    {
        const bool found = std::any_of(zones.cbegin(), zones.cend(), [gpio](const ChemiXZoneDefinition& zone)
        {
            return zone.gpio == gpio;
        });
        if(!found)
        {
            error = QString("/api/state does not contain required GPIO %1 zone").arg(gpio);
            return false;
        }
    }

    zones.erase(std::remove_if(zones.begin(), zones.end(), [](const ChemiXZoneDefinition& zone)
    {
        return ZoneOrder(zone.gpio) >= 1000;
    }), zones.end());

    if(zones.size() != kExpectedZoneCount)
    {
        error = QString("Expected 5 supported zones, received %1").arg(zones.size());
        return false;
    }

    return true;
}

bool ChemiXARGBController::Probe()
{
    QList<ChemiXZoneDefinition> ignored;
    QString error;
    const bool ok = ReadState(address_, ignored, error);
    SetConnectionState(ok, error);
    return ok;
}

bool ChemiXARGBController::ReconnectAndRestore()
{
    if(!Probe())
    {
        return false;
    }

    for(QByteArray& cached : last_payloads_)
    {
        cached.clear();
    }
    DeviceUpdateLEDs();
    return IsOnline();
}

bool ChemiXARGBController::IsOnline() const
{
    return online_.load();
}

QString ChemiXARGBController::LastError() const
{
    std::lock_guard<std::mutex> lock(status_mutex_);
    return last_error_;
}

QString ChemiXARGBController::Address() const
{
    return address_;
}

const QList<ChemiXZoneDefinition>& ChemiXARGBController::ZoneDefinitions() const
{
    return zone_definitions_;
}

void ChemiXARGBController::SetupZones()
{
    zones.clear();
    leds.clear();

    for(const ChemiXZoneDefinition& definition : zone_definitions_)
    {
        zone new_zone;
        new_zone.name = definition.display_name.toStdString();
        new_zone.type = ZONE_TYPE_LINEAR;
        new_zone.leds_count = static_cast<unsigned int>(definition.led_count);
        new_zone.leds_min = new_zone.leds_count;
        new_zone.leds_max = new_zone.leds_count;
        new_zone.matrix_map = nullptr;
        zones.push_back(new_zone);

        for(int led_index = 0; led_index < definition.led_count; ++led_index)
        {
            led new_led;
            new_led.name = QString("%1 LED %2")
                               .arg(definition.display_name)
                               .arg(led_index + 1)
                               .toStdString();
            new_led.value = static_cast<unsigned int>(definition.id);
            leds.push_back(new_led);
        }
    }
}

void ChemiXARGBController::ResizeZone(int, int)
{
    // Zone sizes are authoritative values read from /api/state.
}

void ChemiXARGBController::DeviceUpdateLEDs()
{
    bool all_ok = true;
    for(int zone_index = 0; zone_index < zones.size(); ++zone_index)
    {
        all_ok = SendZoneFrame(zone_index) && all_ok;
    }
    if(all_ok)
    {
        SetConnectionState(true);
    }
}

void ChemiXARGBController::UpdateZoneLEDs(int zone_index)
{
    SendZoneFrame(zone_index, true);
}

void ChemiXARGBController::UpdateSingleLED(int led_index)
{
    const int zone_index = ZoneForLed(led_index);
    if(zone_index >= 0)
    {
        SendZoneFrame(zone_index, true);
    }
}

void ChemiXARGBController::DeviceUpdateMode()
{
    const bool force = true;
    for(int zone_index = 0; zone_index < zones.size(); ++zone_index)
    {
        SendZoneFrame(zone_index, force);
    }
}

bool ChemiXARGBController::SendZoneFrame(int zone_index, bool force)
{
    if(zone_index < 0 || zone_index >= zones.size())
    {
        return false;
    }

    const bool black = active_mode == 1 || modes[0].brightness == 0;
    const QByteArray payload = BuildFramePayload(zone_index, black);
    if(!force && zone_index < static_cast<int>(last_payloads_.size()) &&
       last_payloads_[zone_index] == payload)
    {
        return true;
    }

    if(PostFrame(zone_index, payload))
    {
        if(zone_index < static_cast<int>(last_payloads_.size()))
        {
            last_payloads_[zone_index] = payload;
        }
        return true;
    }

    for(QByteArray& cached : last_payloads_)
    {
        cached.clear();
    }
    return false;
}

QByteArray ChemiXARGBController::BuildFramePayload(int zone_index, bool black) const
{
    QJsonArray pixels;
    const zone& current_zone = zones[zone_index];
    const unsigned int brightness = modes[0].brightness;

    for(unsigned int led_index = 0; led_index < current_zone.leds_count; ++led_index)
    {
        const RGBColor color = current_zone.colors[led_index];
        const int red = black ? 0 : static_cast<int>(RGBGetRValue(color) * brightness / 255);
        const int green = black ? 0 : static_cast<int>(RGBGetGValue(color) * brightness / 255);
        const int blue = black ? 0 : static_cast<int>(RGBGetBValue(color) * brightness / 255);
        QJsonArray pixel;
        pixel.append(red);
        pixel.append(green);
        pixel.append(blue);
        pixels.append(pixel);
    }

    QJsonObject root;
    root.insert("zone", zone_definitions_[zone_index].id);
    root.insert("pixels", pixels);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool ChemiXARGBController::PostFrame(int, const QByteArray& payload)
{
    QByteArray response;
    int status = 0;
    QString error;
    const bool ok = http_.PostJson("/api/frame", payload, response, status, error);
    SetConnectionState(ok, error);
    return ok;
}

void ChemiXARGBController::SetConnectionState(bool online, const QString& error)
{
    online_.store(online);
    std::lock_guard<std::mutex> lock(status_mutex_);
    last_error_ = online ? QString() : error;
}

int ChemiXARGBController::ZoneForLed(int led_index) const
{
    if(led_index < 0)
    {
        return -1;
    }
    for(int zone_index = 0; zone_index < zones.size(); ++zone_index)
    {
        const zone& current_zone = zones[zone_index];
        if(static_cast<unsigned int>(led_index) >= current_zone.start_idx &&
           static_cast<unsigned int>(led_index) < current_zone.start_idx + current_zone.leds_count)
        {
            return zone_index;
        }
    }
    return -1;
}
