#include "Language.h"
#include "English.h"
#include <QtWidgets>

namespace ui {
namespace {
bool useEnglish = false;

const QHash<QString, QString> &dictionary() {
    static const auto words = [] {
        QHash<QString, QString> map;
        for (const auto &entry : englishLabels)
            map.insert(QString::fromUtf8(entry.source), QString::fromUtf8(entry.english));
        return map;
    }();
    return words;
}

// Limit substitutions to UI captions. Database values, editable fields,
// tree and table cells, file names and protocol strings retain their original text.
class Labels final : public QObject {
    bool updating = false;
    void updateWidget(QWidget *widget, bool firstShow) {
        // User-provided display text can equal a caption in the dictionary.
        if (widget->property("rawDisplayText").toBool())
            return;
        if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
            auto label = text(button->text());
            if (label != button->text()) {
                button->setText(label);
                if (!button->isCheckable() && button->maximumWidth() == button->minimumWidth() &&
                    button->maximumWidth() >= 44 && button->sizeHint().width() > button->width())
                    button->setFixedWidth(qMin(button->sizeHint().width(), 175));
            }
        } else if (auto *label = qobject_cast<QLabel *>(widget)) {
            if (!label->text().isEmpty() && label->objectName() != "scanStatus" &&
                !label->objectName().startsWith("deviceReading")) {
                const auto translated = text(label->text());
                if (translated != label->text())
                    label->setText(translated);
            }
        } else if (auto *group = qobject_cast<QGroupBox *>(widget)) {
            auto title = text(group->title());
            if (title != group->title())
                group->setTitle(title);
        }
        if (!firstShow)
            return;
        // Buttons and sliders carry the fixed captions of icon-only controls.
        if ((qobject_cast<QAbstractButton *>(widget) || qobject_cast<QSlider *>(widget)) &&
            !widget->accessibleName().isEmpty())
            widget->setAccessibleName(text(widget->accessibleName()));
        if (widget->isWindow())
            widget->setWindowTitle(text(widget->windowTitle()));
        if (!widget->toolTip().isEmpty())
            widget->setToolTip(text(widget->toolTip()));
        if (auto *edit = qobject_cast<QLineEdit *>(widget))
            edit->setPlaceholderText(text(edit->placeholderText()));
        if (auto *edit = qobject_cast<QPlainTextEdit *>(widget))
            edit->setPlaceholderText(text(edit->placeholderText()));
        auto translateSpin = [](auto *spin) {
            QSignalBlocker block(spin);
            spin->setPrefix(text(spin->prefix()));
            spin->setSuffix(text(spin->suffix()));
            const auto special = spin->specialValueText();
            spin->setSpecialValueText(special == "关闭" ? QStringLiteral("Off") : text(special));
        };
        if (auto *spin = qobject_cast<QSpinBox *>(widget))
            translateSpin(spin);
        else if (auto *spin = qobject_cast<QDoubleSpinBox *>(widget))
            translateSpin(spin);
        if (auto *combo = qobject_cast<QComboBox *>(widget)) {
            combo->setPlaceholderText(text(combo->placeholderText()));
            const auto key = combo->objectName();
            if (combo->isEditable() || key == "mapDevice" || key == "imageMapDevice" ||
                key == "operatorList" || key == "nvrHost" || key == "fleetRecorder" ||
                key == "lensTableLocal" || key == "searchFilter" || key == "fleetKind" ||
                key.startsWith("serialPort") || key.startsWith("serialRate") || key == "desktop/language")
                return;
            QSignalBlocker block(combo);
            for (int row = 0; row < combo->count(); ++row) {
                const auto current = combo->itemText(row);
                const auto label = text(current);
                if (label != current)
                    combo->setItemText(row, label);
            }
        }
        if (auto *tabs = qobject_cast<QTabBar *>(widget)) {
            for (int i = 0; i < tabs->count(); ++i) {
                const auto caption = text(tabs->tabText(i));
                if (caption != tabs->tabText(i))
                    tabs->setTabText(i, caption);
            }
        }
        if (auto *table = qobject_cast<QTableWidget *>(widget)) {
            QSignalBlocker block(table);
            for (int i = 0; i < table->columnCount(); ++i)
                if (auto *item = table->horizontalHeaderItem(i))
                    item->setText(text(item->text()));
        }
        if (auto *menu = qobject_cast<QMenu *>(widget)) {
            for (auto *entry : menu->actions())
                entry->setText(text(entry->text()));
        }
    }
    bool eventFilter(QObject *source, QEvent *event) override {
        if (updating || (event->type() != QEvent::Show && event->type() != QEvent::LayoutRequest))
            return false;
        auto *widget = qobject_cast<QWidget *>(source);
        if (!widget)
            return false;
        QScopedValueRollback<bool> guard(updating, true);
        if (event->type() == QEvent::Show)
            updateWidget(widget, true);
        else if (widget->isVisible()) {
            // Switching pages and changing device state can replace button text.
            const auto items = widget->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
            for (auto *item : items)
                if (!item->isHidden())
                    updateWidget(item, false);
        }
        return false;
    }

  public:
    using QObject::QObject;
};
} // namespace

QString text(const QString &source) {
    if (!useEnglish || source.isEmpty() || source.size() > 1024)
        return source;
    const auto &dict = dictionary();
    const auto hit = dict.constFind(source);
    if (hit != dict.cend())
        return hit.value();
    if (source.size() == 4 && source.at(2) == ' ' && source.back() >= 'A' && source.back() <= 'D') {
        if (source.startsWith("打开"))
            return "Open " + source.right(1);
        if (source.startsWith("关闭"))
            return "Close " + source.right(1);
    }
    if (source.endsWith(" 分屏") || source.endsWith(" 画面") || source.endsWith(" 分钟")) {
        const auto number = source.chopped(3);
        if (number.toInt() > 0)
            return number + (source.endsWith(" 分钟") ? " min" : number == "1" ? " view" : " views");
    }
    if (source.startsWith("移除所选 (") && source.endsWith(')'))
        return "Remove " + source.mid(5);
    if (source.startsWith("通道 ") && source.mid(3).toInt() > 0)
        return "Channel " + source.mid(3);
    if (source.endsWith(" 秒") && source.chopped(2).toDouble() > 0)
        return source.chopped(2) + " s";
    return source;
}

QString codedCaption(const QString &value) {
    const auto suffix = value.indexOf("  ·  ");
    return suffix > 0 ? text(value.left(suffix)) + value.mid(suffix) : value;
}

bool english() {
    return useEnglish;
}

void installLanguage() {
    if (useEnglish || QSettings().value("desktop/language", 0).toInt() != 1)
        return;
    useEnglish = true;
    qApp->installEventFilter(new Labels(qApp));
}
} // namespace ui
