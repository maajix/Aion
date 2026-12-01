#pragma once

#include <QFile>
#include <QHash>
#include <QLocale>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QQmlEngine>
#include <QTranslator>
#include <QCoreApplication>

// Dictionary translator: maps English source strings to German without Qt's lrelease tooling.
class MapTranslator : public QTranslator
{
public:
    explicit MapTranslator(QObject *parent = nullptr) : QTranslator(parent)
    {
        QFile file(":/de.json");
        if (file.open(QIODevice::ReadOnly)) {
            const auto object = QJsonDocument::fromJson(file.readAll()).object();
            for (auto it = object.begin(); it != object.end(); ++it)
                words.insert(it.key(), it.value().toString());
        }
    }
    QString translate(const char *, const char *source, const char *, int) const override
    {
        return words.value(QString::fromUtf8(source));
    }
    bool isEmpty() const override { return words.isEmpty(); }

private:
    QHash<QString, QString> words;
};

class Localizer : public QObject
{
    Q_OBJECT
public:
    explicit Localizer(QQmlEngine *engine) : QObject(engine), engine(engine) {}

    Q_INVOKABLE QString deviceLanguage() const
    {
        const auto language = QLocale::system().uiLanguages().value(0);
        return QLocale(language).language() == QLocale::German ? "de" : "en";
    }

    Q_INVOKABLE void setLanguage(const QString &code)
    {
        if (code == current)
            return;
        current = code;
        if (german) {
            QCoreApplication::removeTranslator(german);
            delete german;
            german = nullptr;
        }
        QLocale::setDefault(code == "de" ? QLocale(QLocale::German, QLocale::Germany)
                                         : QLocale(QLocale::English, QLocale::UnitedStates));
        if (code == "de") {
            german = new MapTranslator(this);
            QCoreApplication::installTranslator(german);
        }
        engine->retranslate();
    }

private:
    QQmlEngine *engine;
    MapTranslator *german = nullptr;
    QString current;
};
