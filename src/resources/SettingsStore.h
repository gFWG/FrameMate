#pragma once
#include "desktop/AppComposition.h"
#include <QFont>
#include <QVariantMap>

namespace myasr::resources {
using namespace myasr::core;
class ModelStore;
struct DictionaryCandidate {
    DictVersion version;
    std::function<void()> publish; // GUI-thread completion for an injected validator
    std::shared_ptr<const lexicon::VocabularyIndex> index;
};
using ValidateDictionary = std::function<std::optional<DictionaryCandidate>(
    quint64, const QString&, QString& error)>;

// The GUI owns this object. Its single file worker owns the successful disk image.
class SettingsStore : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool needsRepair READ needsRepair NOTIFY changed)
    Q_PROPERTY(bool saving READ saving NOTIFY changed)
    Q_PROPERTY(bool hasKey READ hasKey NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(QString dictionaryMessage READ dictionaryMessage NOTIFY changed)
    Q_PROPERTY(QVariantMap values READ values NOTIFY changed)
    Q_PROPERTY(QVariantMap options READ options CONSTANT)
public:
    SettingsStore(desktop::AppComposition&, QString path, bool lockHeld=true,
                  ValidateDictionary validate={});
    ~SettingsStore() override;
    void load();
    bool installForm(ModelStore* models=nullptr, QObject* ocrController=nullptr);
    bool ready() const;
    bool needsRepair() const;
    bool saving() const;
    bool hasKey() const;
    int pending() const;
    QString message() const;
    QString problem() const;
    QString dictionaryMessage() const;
    QVariantMap values() const;
    QVariantMap options() const;
    void saveGeometry(const Geometry&);
    Q_INVOKABLE void saveMode(QString mode);
    void submit(QVariantMap changes, KeyEdit, QString key, bool repair=false);
    Q_INVOKABLE void save(QVariantMap changes, QString intent, QString key, bool repair);
    Q_INVOKABLE QFont previewFont(QStringList families,double points) const;
    Q_INVOKABLE QFont previewFont(QStringList families,double points,int weight,double letterSpacing) const;
    Q_INVOKABLE QStringList availableFonts(QString language) const;
    Q_INVOKABLE QString localPath(QUrl url) const;
signals:
    void changed();
    void saved();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
