#include "ChemiXARGBPlugin.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringList>
#include <QVBoxLayout>

#include <cstdio>

ChemiXARGBPlugin::~ChemiXARGBPlugin()
{
    Unload();
}

OpenRGBPluginInfo ChemiXARGBPlugin::GetPluginInfo()
{
    OpenRGBPluginInfo info;
    info.Name = "ChemiX ARGB Fan Controller";
    info.Description = "Adds the ChemiX ESP8266 HTTP ARGB controller as a native OpenRGB device";
    info.Version = "1.0.0";
    info.Commit = "local";
    info.URL = "https://openrgb.org";
    info.Location = OPENRGB_PLUGIN_LOCATION_SETTINGS;
    info.Label = "ChemiX ARGB";
    info.TabIconString = "";
    return info;
}

unsigned int ChemiXARGBPlugin::GetPluginAPIVersion()
{
    return OPENRGB_PLUGIN_API_VERSION;
}

void ChemiXARGBPlugin::Load(ResourceManagerInterface* resource_manager_ptr)
{
    resource_manager_ = resource_manager_ptr;
    unloaded_ = false;
    LoadSettings();

    reconnect_timer_ = new QTimer(this);
    reconnect_timer_->setInterval(5000);
    connect(reconnect_timer_, &QTimer::timeout, this, [this]()
    {
        if(unloaded_)
        {
            return;
        }
        if(controller_ == nullptr)
        {
            DetectAndRegister(false);
        }
        else if(!controller_->IsOnline())
        {
            controller_->ReconnectAndRestore();
            RefreshUi();
        }
        else
        {
            RefreshUi();
        }
    });

    DetectAndRegister(false);
    reconnect_timer_->start();
}

QWidget* ChemiXARGBPlugin::GetWidget()
{
    if(widget_ != nullptr)
    {
        return widget_;
    }

    widget_ = new QWidget();
    QVBoxLayout* root_layout = new QVBoxLayout(widget_);

    QLabel* description = new QLabel(
        "Native OpenRGB controller for the ESP8266 HTTP API. The default address is "
        "192.168.1.16; enter another address below to configure it manually.", widget_);
    description->setWordWrap(true);
    root_layout->addWidget(description);

    QGroupBox* connection_group = new QGroupBox("Controller connection", widget_);
    QFormLayout* form = new QFormLayout(connection_group);
    address_edit_ = new QLineEdit(configured_address_, connection_group);
    address_edit_->setPlaceholderText("192.168.1.16");
    form->addRow("HTTP address:", address_edit_);

    QHBoxLayout* buttons = new QHBoxLayout();
    connect_button_ = new QPushButton("Save and connect", connection_group);
    QPushButton* rescan_button = new QPushButton("Reconnect / rescan", connection_group);
    buttons->addWidget(connect_button_);
    buttons->addWidget(rescan_button);
    form->addRow(buttons);
    root_layout->addWidget(connection_group);

    status_label_ = new QLabel(widget_);
    status_label_->setWordWrap(true);
    root_layout->addWidget(status_label_);

    zones_label_ = new QLabel(widget_);
    zones_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    zones_label_->setWordWrap(true);
    root_layout->addWidget(zones_label_);
    root_layout->addStretch(1);

    connect(connect_button_, &QPushButton::clicked, this, [this]()
    {
        configured_address_ = address_edit_->text().trimmed();
        DetectAndRegister(true);
    });
    connect(rescan_button, &QPushButton::clicked, this, [this]()
    {
        configured_address_ = address_edit_->text().trimmed();
        DetectAndRegister(false);
    });

    RefreshUi();
    return widget_;
}

QMenu* ChemiXARGBPlugin::GetTrayMenu()
{
    return nullptr;
}

void ChemiXARGBPlugin::Unload()
{
    if(unloaded_)
    {
        return;
    }
    unloaded_ = true;

    if(reconnect_timer_ != nullptr)
    {
        reconnect_timer_->stop();
    }
    RemoveController();
    resource_manager_ = nullptr;
}

void ChemiXARGBPlugin::DetectAndRegister(bool save_address)
{
    if(resource_manager_ == nullptr || unloaded_)
    {
        return;
    }

    QString normalized;
    QString error;
    if(!HttpClient::NormalizeAddress(configured_address_, normalized, error))
    {
        status_message_ = error;
        RefreshUi();
        return;
    }
    configured_address_ = normalized;
    if(address_edit_ != nullptr)
    {
        address_edit_->setText(configured_address_);
    }

    QList<ChemiXZoneDefinition> zones;
    if(!ChemiXARGBController::ReadState(configured_address_, zones, error))
    {
        status_message_ = "Offline: " + error;
        std::fprintf(stderr, "[ChemiXARGBPlugin] %s\n", status_message_.toUtf8().constData());
        RefreshUi();
        return;
    }

    RemoveController();
    controller_ = new ChemiXARGBController(configured_address_, zones);
    resource_manager_->RegisterRGBController(controller_);
    status_message_ = "Connected: " + configured_address_;
    std::printf("[ChemiXARGBPlugin] Registered ChemiX ARGB Fan Controller at %s\n",
                configured_address_.toUtf8().constData());

    if(save_address)
    {
        if(!SaveSettings(error))
        {
            status_message_ += " (settings save failed: " + error + ")";
        }
    }
    RefreshUi();
}

void ChemiXARGBPlugin::RemoveController()
{
    if(controller_ == nullptr)
    {
        return;
    }
    if(resource_manager_ != nullptr)
    {
        resource_manager_->UnregisterRGBController(controller_);
    }
    delete controller_;
    controller_ = nullptr;
}

void ChemiXARGBPlugin::LoadSettings()
{
    const QString path = SettingsFilePath();
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly))
    {
        return;
    }

    QJsonParseError parse_error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parse_error);
    if(parse_error.error == QJsonParseError::NoError && document.isObject())
    {
        configured_address_ = document.object().value("address").toString(configured_address_);
    }
}

bool ChemiXARGBPlugin::SaveSettings(QString& error) const
{
    const QString path = SettingsFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly))
    {
        error = file.errorString();
        return false;
    }

    QJsonObject root;
    root.insert("address", configured_address_);
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if(!file.commit())
    {
        error = file.errorString();
        return false;
    }
    return true;
}

void ChemiXARGBPlugin::RefreshUi()
{
    if(status_label_ == nullptr || zones_label_ == nullptr)
    {
        return;
    }

    if(controller_ != nullptr)
    {
        if(controller_->IsOnline())
        {
            status_label_->setText("Status: connected to " + controller_->Address());
            status_label_->setStyleSheet("color: #39b54a; font-weight: 600;");
        }
        else
        {
            status_label_->setText("Status: disconnected; automatic retry active. " + controller_->LastError());
            status_label_->setStyleSheet("color: #e67e22; font-weight: 600;");
        }
        zones_label_->setText(ZoneSummary(controller_->ZoneDefinitions()));
    }
    else
    {
        status_label_->setText("Status: " + status_message_ + " — automatic retry every 5 seconds");
        status_label_->setStyleSheet("color: #e67e22; font-weight: 600;");
        zones_label_->setText("No zones registered.");
    }
}

QString ChemiXARGBPlugin::SettingsFilePath() const
{
    if(resource_manager_ == nullptr)
    {
        return QDir::homePath() + "/.config/OpenRGB/ChemiXARGBPlugin.json";
    }
    const filesystem::path directory = resource_manager_->GetConfigurationDirectory();
    return QDir(QString::fromStdWString(directory.wstring())).filePath("ChemiXARGBPlugin.json");
}

QString ChemiXARGBPlugin::ZoneSummary(const QList<ChemiXZoneDefinition>& zones) const
{
    QStringList lines;
    lines << "Registered zones:";
    for(const ChemiXZoneDefinition& zone : zones)
    {
        lines << QString("• %1 — GPIO %2 — %3 LED (API zone %4)")
                     .arg(zone.display_name)
                     .arg(zone.gpio)
                     .arg(zone.led_count)
                     .arg(zone.id);
    }
    return lines.join('\n');
}
