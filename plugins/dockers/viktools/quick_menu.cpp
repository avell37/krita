/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *
 *  A radial menu filled by the user with any Krita actions.
 */
#include "quick_menu.h"

#include <QAction>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtMath>

#include <kconfiggroup.h>
#include <ksharedconfig.h>

#include <KisViewManager.h>
#include <kactioncollection.h>
#include <kis_action_registry.h>

namespace
{
struct Item {
    QString action;
    QString title;
    QString icon; // path to a custom icon, empty: the icon of the action
};

KConfigGroup config()
{
    return KSharedConfig::openConfig()->group("VikQuickMenu");
}

QVector<Item> loadItems()
{
    QVector<Item> items;
    if (!config().hasKey("items")) {
        const QStringList defaults = {"edit_undo", "edit_redo", "add_new_paint_layer",
                                      "mirror_canvas", "vik_grayscale", "erase_action"};
        for (const QString &name : defaults) {
            items << Item{name, QString(), QString()};
        }
        return items;
    }
    const QJsonArray array = QJsonDocument::fromJson(config().readEntry("items", QString()).toUtf8()).array();
    for (const QJsonValue &value : array) {
        const QJsonObject o = value.toObject();
        items << Item{o["action"].toString(), o["title"].toString(), o["icon"].toString()};
    }
    return items;
}

void saveItems(const QVector<Item> &items)
{
    QJsonArray array;
    for (const Item &item : items) {
        array << QJsonObject{{"action", item.action}, {"title", item.title}, {"icon", item.icon}};
    }
    config().writeEntry("items", QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
    config().sync();
}

int menuRadius()
{
    return qBound(70, config().readEntry("radius", 130), 300);
}

QAction *findAction(KisViewManager *viewManager, const QString &name)
{
    return viewManager->actionCollection()->action(name);
}

QString plainText(const QAction *action)
{
    QString text = action->text();
    text.remove(QLatin1Char('&'));
    return text;
}

QIcon itemIcon(const Item &item, const QAction *action)
{
    if (!item.icon.isEmpty()) {
        return QIcon(item.icon);
    }
    return action ? action->icon() : QIcon();
}

class RadialMenu : public QWidget
{
public:
    explicit RadialMenu(KisViewManager *viewManager)
        : QWidget(nullptr, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint)
        , m_viewManager(viewManager)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_DeleteOnClose);

        const QVector<Item> items = loadItems();
        const int radius = menuRadius();
        const QSize buttonSize(92, 62);
        const int side = 2 * radius + buttonSize.width() + 8;
        resize(side, side);
        const QPoint center(side / 2, side / 2);

        for (int i = 0; i < items.size(); ++i) {
            QAction *action = findAction(viewManager, items[i].action);
            const double angle = -M_PI / 2 + 2 * M_PI * i / items.size();
            const QString title = !items[i].title.isEmpty() ? items[i].title
                                  : action ? plainText(action) : items[i].action;

            QToolButton *button = new QToolButton(this);
            button->setFixedSize(buttonSize);
            button->setIconSize(QSize(26, 26));
            button->setIcon(itemIcon(items[i], action));
            button->setToolButtonStyle(button->icon().isNull() ? Qt::ToolButtonTextOnly
                                                                : Qt::ToolButtonTextUnderIcon);
            button->setText(button->fontMetrics().elidedText(title, Qt::ElideRight, buttonSize.width() - 8));
            button->setToolTip(title);
            button->setEnabled(action && action->isEnabled());
            button->setAutoFillBackground(true);
            button->move(center + QPoint(qRound(radius * qCos(angle)), qRound(radius * qSin(angle)))
                         - QPoint(buttonSize.width() / 2, buttonSize.height() / 2));

            QPointer<QAction> target(action);
            connect(button, &QToolButton::clicked, this, [this, target]() {
                close();
                if (target) {
                    // run after the popup has returned the focus to Krita
                    QTimer::singleShot(0, target.data(), &QAction::trigger);
                }
            });
        }

        QToolButton *editButton = new QToolButton(this);
        editButton->setText(QStringLiteral("⚙"));
        editButton->setToolTip(QStringLiteral("Настроить меню"));
        editButton->setFixedSize(40, 40);
        editButton->setAutoFillBackground(true);
        editButton->move(center - QPoint(20, 20));
        connect(editButton, &QToolButton::clicked, this, [this]() {
            KisViewManager *vm = m_viewManager;
            close();
            QTimer::singleShot(0, vm, [vm]() { VikQuickMenu::edit(vm); });
        });
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor ring = palette().color(QPalette::Window);
        ring.setAlpha(130);
        p.setPen(QPen(ring, 2));
        p.setBrush(Qt::NoBrush);
        const int radius = menuRadius();
        p.drawEllipse(rect().center(), radius, radius);
    }

    // Pressing the same hotkey again closes the menu
    void keyPressEvent(QKeyEvent *event) override
    {
        QAction *self = findAction(m_viewManager, "vik_quick_menu");
        const QKeySequence pressed(event->key() | int(event->modifiers()));
        if (event->key() == Qt::Key_Escape || (self && self->shortcuts().contains(pressed))) {
            close();
            return;
        }
        QWidget::keyPressEvent(event);
    }

private:
    KisViewManager *m_viewManager;
};

/// Picks one of the actions of Krita, grouped by category and searchable
QString chooseAction(QWidget *parent, KisViewManager *viewManager)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Выбор действия"));
    dialog.resize(520, 600);
    QVBoxLayout *layout = new QVBoxLayout(&dialog);
    QLineEdit *search = new QLineEdit(&dialog);
    search->setPlaceholderText(QStringLiteral("Поиск…"));
    QTreeWidget *tree = new QTreeWidget(&dialog);
    tree->setHeaderHidden(true);
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(search);
    layout->addWidget(tree);
    layout->addWidget(buttons);

    QMap<QString, QTreeWidgetItem *> categories;
    const QList<QAction *> actions = viewManager->actionCollection()->actions();
    for (QAction *action : actions) {
        const QString name = action->objectName();
        const QString text = plainText(action);
        if (name.isEmpty() || text.isEmpty() || name == "vik_quick_menu") {
            continue;
        }
        QString category = KisActionRegistry::instance()->fetchActionCategory(name).categoryName;
        if (category.isEmpty()) {
            category = QStringLiteral("Прочее");
        }
        QTreeWidgetItem *&top = categories[category];
        if (!top) {
            top = new QTreeWidgetItem(tree, {category});
        }
        QTreeWidgetItem *item = new QTreeWidgetItem(top, {text});
        item->setIcon(0, action->icon());
        item->setData(0, Qt::UserRole, name);
    }
    tree->sortItems(0, Qt::AscendingOrder);

    QObject::connect(search, &QLineEdit::textChanged, tree, [tree](const QString &filter) {
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem *top = tree->topLevelItem(i);
            bool any = false;
            for (int j = 0; j < top->childCount(); ++j) {
                QTreeWidgetItem *child = top->child(j);
                const bool match = child->text(0).contains(filter, Qt::CaseInsensitive)
                                   || child->data(0, Qt::UserRole).toString().contains(filter, Qt::CaseInsensitive);
                child->setHidden(!match);
                any |= match;
            }
            top->setHidden(!any);
            top->setExpanded(any && !filter.isEmpty());
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(tree, &QTreeWidget::itemDoubleClicked, &dialog, [&dialog](QTreeWidgetItem *item) {
        if (!item->data(0, Qt::UserRole).toString().isEmpty()) {
            dialog.accept();
        }
    });

    if (dialog.exec() != QDialog::Accepted || !tree->currentItem()) {
        return QString();
    }
    return tree->currentItem()->data(0, Qt::UserRole).toString();
}
}

void VikQuickMenu::popup(KisViewManager *viewManager)
{
    RadialMenu *menu = new RadialMenu(viewManager);
    const QPoint cursor = QCursor::pos();
    QPoint topLeft = cursor - QPoint(menu->width() / 2, menu->height() / 2);
    if (QScreen *screen = QGuiApplication::screenAt(cursor)) {
        const QRect area = screen->availableGeometry();
        topLeft.setX(qBound(area.left(), topLeft.x(), area.right() - menu->width()));
        topLeft.setY(qBound(area.top(), topLeft.y(), area.bottom() - menu->height()));
    }
    menu->move(topLeft);
    menu->show();
    menu->setFocus();
}

void VikQuickMenu::edit(KisViewManager *viewManager)
{
    QDialog dialog(viewManager->mainWindowAsQWidget());
    dialog.setWindowTitle(QStringLiteral("Настройка Quick Menu"));
    dialog.resize(560, 480);

    QVector<Item> items = loadItems();

    QHBoxLayout *layout = new QHBoxLayout(&dialog);
    QListWidget *list = new QListWidget(&dialog);
    layout->addWidget(list, 1);
    QVBoxLayout *side = new QVBoxLayout;
    layout->addLayout(side);

    auto refresh = [&](int current) {
        list->clear();
        for (const Item &item : items) {
            QAction *action = findAction(viewManager, item.action);
            const QString title = !item.title.isEmpty() ? item.title : action ? plainText(action) : item.action;
            list->addItem(new QListWidgetItem(itemIcon(item, action), title));
        }
        list->setCurrentRow(qBound(-1, current, items.size() - 1));
    };

    auto button = [&](const QString &text, std::function<void()> callback) {
        QPushButton *b = new QPushButton(text, &dialog);
        b->setAutoDefault(false);
        side->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, &dialog, callback);
    };
    auto selected = [&]() { return list->currentRow(); };

    button(QStringLiteral("Добавить действие…"), [&]() {
        const QString name = chooseAction(&dialog, viewManager);
        if (!name.isEmpty()) {
            items << Item{name, QString(), QString()};
            refresh(items.size() - 1);
        }
    });
    button(QStringLiteral("Заменить действие…"), [&]() {
        const int row = selected();
        if (row < 0) return;
        const QString name = chooseAction(&dialog, viewManager);
        if (!name.isEmpty()) {
            items[row] = Item{name, QString(), QString()};
            refresh(row);
        }
    });
    button(QStringLiteral("Переименовать…"), [&]() {
        const int row = selected();
        if (row < 0) return;
        bool ok = false;
        const QString title = QInputDialog::getText(&dialog, QStringLiteral("Название кнопки"),
                                                    QStringLiteral("Название (пусто — стандартное):"),
                                                    QLineEdit::Normal, list->item(row)->text(), &ok);
        if (ok) {
            items[row].title = title;
            refresh(row);
        }
    });
    button(QStringLiteral("Свой значок…"), [&]() {
        const int row = selected();
        if (row < 0) return;
        const QString file = QFileDialog::getOpenFileName(&dialog, QStringLiteral("Значок"), QString(),
                                                          QStringLiteral("Картинки (*.png *.svg *.jpg)"));
        items[row].icon = file; // cancel resets to the standard icon
        refresh(row);
    });
    auto moveItem = [&](int step) {
        const int row = selected();
        if (row < 0 || row + step < 0 || row + step >= items.size()) return;
        std::swap(items[row], items[row + step]);
        refresh(row + step);
    };
    button(QStringLiteral("Выше (против часовой)"), [&]() { moveItem(-1); });
    button(QStringLiteral("Ниже (по часовой)"), [&]() { moveItem(1); });
    button(QStringLiteral("Удалить"), [&]() {
        const int row = selected();
        if (row < 0) return;
        items.removeAt(row);
        refresh(row);
    });
    button(QStringLiteral("Очистить всё"), [&]() {
        items.clear();
        refresh(-1);
    });

    side->addWidget(new QLabel(QStringLiteral("Размер меню:"), &dialog));
    QSpinBox *radius = new QSpinBox(&dialog);
    radius->setRange(70, 300);
    radius->setValue(menuRadius());
    side->addWidget(radius);
    button(QStringLiteral("Горячая клавиша…"), [&]() {
        if (QAction *shortcuts = findAction(viewManager, "options_configure_keybinding")) {
            shortcuts->trigger();
        }
    });
    side->addStretch();

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    side->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    refresh(0);
    if (dialog.exec() == QDialog::Accepted) {
        config().writeEntry("radius", radius->value());
        saveItems(items);
    }
}
