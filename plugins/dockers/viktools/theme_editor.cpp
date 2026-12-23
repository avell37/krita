/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *
 *  Independent colors of the interface parts, saved as named themes.
 */
#include "theme_editor.h"

#include <QApplication>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QGridLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPalette>
#include <QPushButton>
#include <QTimer>
#include <QVector>

#include <kconfiggroup.h>
#include <ksharedconfig.h>

#include <kis_config_notifier.h>

namespace
{
struct Role {
    const char *key;
    const char *title;
};

const Role roles[] = {
    {"background", "Фон интерфейса и панелей"},
    {"button", "Фон кнопок"},
    {"border", "Обводка кнопок"},
    {"workspace", "Фон вокруг холста"},
    {"highlight", "Выделение (активные элементы)"},
    {"text", "Цвет текста"},
};

KConfigGroup config()
{
    return KSharedConfig::openConfig()->group("VikTheme");
}

QJsonObject readObject(const char *key)
{
    return QJsonDocument::fromJson(config().readEntry(key, QString()).toUtf8()).object();
}

void writeObject(const char *key, const QJsonObject &object)
{
    config().writeEntry(key, QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)));
    config().sync();
}

/// Sets or restores the color of the area around the canvas, which is a setting of Krita itself
void applyWorkspace(const QColor &color)
{
    KConfigGroup krita = KSharedConfig::openConfig()->group(QString());
    if (color.isValid()) {
        if (!config().hasKey("originalWorkspace")) {
            config().writeEntry("originalWorkspace", krita.readEntry("canvasBorderColor", QColor(64, 64, 64)));
        }
        krita.writeEntry("canvasBorderColor", color);
    } else if (config().hasKey("originalWorkspace")) {
        krita.writeEntry("canvasBorderColor", config().readEntry("originalWorkspace", QColor(64, 64, 64)));
        config().deleteEntry("originalWorkspace");
    } else {
        return;
    }
    krita.sync();
    KisConfigNotifier::instance()->notifyConfigChanged();
}

class ThemeApplier : public QObject
{
public:
    ThemeApplier()
        : QObject(qApp)
    {
        qApp->installEventFilter(this);
    }

    void apply()
    {
        m_applying = true;
        const QJsonObject colors = readObject("current");
        auto color = [&colors](const char *key) { return QColor(colors[QLatin1String(key)].toString()); };
        const QColor background = color("background");
        const QColor button = color("button");
        const QColor border = color("border");
        const QColor highlight = color("highlight");
        const QColor text = color("text");

        QPalette palette = m_base;
        auto set = [&palette](QPalette::ColorRole role, const QColor &c) {
            if (c.isValid()) {
                palette.setColor(QPalette::All, role, c);
            }
        };
        if (background.isValid()) {
            set(QPalette::Window, background);
            set(QPalette::Base, background.darker(115));
            set(QPalette::AlternateBase, background.darker(105));
            set(QPalette::ToolTipBase, background);
        }
        set(QPalette::Button, button);
        set(QPalette::Highlight, highlight);
        set(QPalette::WindowText, text);
        set(QPalette::Text, text);
        set(QPalette::ButtonText, text);
        set(QPalette::ToolTipText, text);
        qApp->setPalette(palette);

        // Only paint: no sizes, paddings or positions are changed
        QString css;
        if (button.isValid() || border.isValid()) {
            QString rules;
            if (button.isValid()) {
                rules += QString("background-color: %1;").arg(button.name());
            }
            rules += QString("border: 1px solid %1; border-radius: 2px;")
                         .arg((border.isValid() ? border : button.darker(130)).name());
            css += QString("QPushButton, QToolButton { %1 }").arg(rules);
        }
        if (highlight.isValid()) {
            css += QString("QPushButton:checked, QToolButton:checked, QPushButton:pressed, QToolButton:pressed"
                           " { background-color: %1; }").arg(highlight.name());
        }
        if (qApp->styleSheet() != css && (!css.isEmpty() || m_styleSheetSet)) {
            qApp->setStyleSheet(css);
            m_styleSheetSet = !css.isEmpty();
        }
        applyWorkspace(color("workspace"));
        m_applying = false;
    }

    /// The palette without our colors, needed to reset
    void rememberBase()
    {
        m_base = qApp->palette();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // Krita switched its own theme: take it as the new base and put our colors on top
        if (watched == qApp && event->type() == QEvent::ApplicationPaletteChange && !m_applying && !m_pending) {
            m_pending = true;
            QTimer::singleShot(0, this, [this]() {
                rememberBase();
                if (!readObject("current").isEmpty()) {
                    apply();
                }
                m_pending = false;
            });
        }
        return false;
    }

private:
    QPalette m_base;
    bool m_applying = false;
    bool m_pending = false;
    bool m_styleSheetSet = false;
};

ThemeApplier *applier()
{
    static ThemeApplier *instance = nullptr;
    if (!instance) {
        instance = new ThemeApplier;
        instance->rememberBase();
    }
    return instance;
}
}

void VikTheme::install()
{
    static bool installed = false;
    if (installed) {
        return;
    }
    installed = true;
    // Krita applies its own theme while the window is being built, so wait a bit
    QTimer::singleShot(1500, qApp, []() {
        applier()->rememberBase();
        if (!readObject("current").isEmpty()) {
            applier()->apply();
        }
    });
}

void VikTheme::edit(QWidget *parent)
{
    ThemeApplier *theme = applier();
    const QJsonObject before = readObject("current");

    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Цвета интерфейса"));
    QGridLayout *grid = new QGridLayout(&dialog);

    QComboBox *themes = new QComboBox(&dialog);
    QPushButton *saveTheme = new QPushButton(QStringLiteral("Сохранить как тему…"), &dialog);
    QPushButton *deleteTheme = new QPushButton(QStringLiteral("Удалить тему"), &dialog);
    grid->addWidget(themes, 0, 0);
    grid->addWidget(saveTheme, 0, 1);
    grid->addWidget(deleteTheme, 0, 2);

    QVector<QPushButton *> swatches;
    auto refresh = [&]() {
        const QJsonObject colors = readObject("current");
        for (int i = 0; i < swatches.size(); ++i) {
            const QString name = colors[QLatin1String(roles[i].key)].toString();
            swatches[i]->setText(name.isEmpty() ? QStringLiteral("стандартный") : name);
            swatches[i]->setStyleSheet(name.isEmpty() ? QString()
                : QString("background-color: %1; color: %2;")
                      .arg(name, QColor(name).lightness() > 128 ? "black" : "white"));
        }
    };
    auto setColor = [&](const char *key, const QString &value) {
        QJsonObject colors = readObject("current");
        if (value.isEmpty()) {
            colors.remove(QLatin1String(key));
        } else {
            colors[QLatin1String(key)] = value;
        }
        writeObject("current", colors);
        theme->apply();
        refresh();
    };
    auto reloadThemes = [&]() {
        themes->clear();
        themes->addItem(QStringLiteral("— выбрать сохранённую тему —"));
        themes->addItems(readObject("themes").keys());
    };

    int row = 1;
    for (const Role &role : roles) {
        grid->addWidget(new QLabel(QString::fromUtf8(role.title), &dialog), row, 0);
        QPushButton *swatch = new QPushButton(&dialog);
        swatch->setAutoDefault(false);
        QPushButton *reset = new QPushButton(QStringLiteral("Сбросить"), &dialog);
        reset->setAutoDefault(false);
        grid->addWidget(swatch, row, 1);
        grid->addWidget(reset, row, 2);
        swatches << swatch;
        const char *key = role.key;
        QObject::connect(swatch, &QPushButton::clicked, &dialog, [&, key]() {
            // the Qt dialog has the color square, HEX and RGB fields
            const QColor initial(readObject("current")[QLatin1String(key)].toString());
            const QColor chosen = QColorDialog::getColor(initial.isValid() ? initial : QColor(Qt::gray), &dialog,
                                                         QString(), QColorDialog::DontUseNativeDialog);
            if (chosen.isValid()) {
                setColor(key, chosen.name());
            }
        });
        QObject::connect(reset, &QPushButton::clicked, &dialog, [&, key]() { setColor(key, QString()); });
        ++row;
    }

    QPushButton *resetAll = new QPushButton(QStringLiteral("Сбросить всё"), &dialog);
    grid->addWidget(resetAll, row, 0);
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    grid->addWidget(buttons, row, 1, 1, 2);

    QObject::connect(resetAll, &QPushButton::clicked, &dialog, [&]() {
        writeObject("current", QJsonObject());
        theme->apply();
        refresh();
    });
    QObject::connect(saveTheme, &QPushButton::clicked, &dialog, [&]() {
        const QString name = QInputDialog::getText(&dialog, QStringLiteral("Новая тема"), QStringLiteral("Название:"));
        if (name.isEmpty()) {
            return;
        }
        QJsonObject all = readObject("themes");
        all[name] = readObject("current");
        writeObject("themes", all);
        reloadThemes();
        themes->setCurrentText(name);
    });
    QObject::connect(deleteTheme, &QPushButton::clicked, &dialog, [&]() {
        QJsonObject all = readObject("themes");
        all.remove(themes->currentText());
        writeObject("themes", all);
        reloadThemes();
    });
    QObject::connect(themes, QOverload<int>::of(&QComboBox::activated), &dialog, [&](int index) {
        if (index <= 0) {
            return;
        }
        writeObject("current", readObject("themes")[themes->currentText()].toObject());
        theme->apply();
        refresh();
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    reloadThemes();
    refresh();
    if (dialog.exec() != QDialog::Accepted) {
        writeObject("current", before);
        theme->apply();
    }
}
