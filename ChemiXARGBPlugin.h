#pragma once

#include "ChemiXARGBController.h"
#include "OpenRGBPluginInterface.h"
#include "ResourceManagerInterface.h"

#include <QLabel>
#include <QLineEdit>
#include <QObject>
#include <QPushButton>
#include <QTimer>
#include <QWidget>

class ChemiXARGBPlugin : public QObject, public OpenRGBPluginInterface
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OpenRGBPluginInterface_IID)
    Q_INTERFACES(OpenRGBPluginInterface)

public:
    ~ChemiXARGBPlugin() override;

    OpenRGBPluginInfo GetPluginInfo() override;
    unsigned int GetPluginAPIVersion() override;

    void Load(ResourceManagerInterface* resource_manager_ptr) override;
    QWidget* GetWidget() override;
    QMenu* GetTrayMenu() override;
    void Unload() override;

private:
    void DetectAndRegister(bool save_address);
    void RemoveController();
    void LoadSettings();
    bool SaveSettings(QString& error) const;
    void RefreshUi();
    QString SettingsFilePath() const;
    QString ZoneSummary(const QList<ChemiXZoneDefinition>& zones) const;

    ResourceManagerInterface* resource_manager_ = nullptr;
    ChemiXARGBController* controller_ = nullptr;
    QWidget* widget_ = nullptr;
    QLineEdit* address_edit_ = nullptr;
    QLabel* status_label_ = nullptr;
    QLabel* zones_label_ = nullptr;
    QPushButton* connect_button_ = nullptr;
    QTimer* reconnect_timer_ = nullptr;
    QString configured_address_ = "http://192.168.1.16";
    QString status_message_ = "Not initialized";
    bool unloaded_ = false;
};
