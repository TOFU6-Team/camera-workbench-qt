// Optional interaction audit. Record application-owned control identifiers only.
// Deliberately omit user-entered values, addresses, free-form labels and screenshots.
#include <QtWidgets>
namespace {
class Trace final : public QObject {
    QFile out;
    QSet<QString> seen;
    void note(const QString &name, const QString &event) {
        if (name.isEmpty() || name.startsWith("qt_") || name == "qt" || name.contains('\n') ||
            name.contains('\t'))
            return;
        const auto row = event + "\t" + name;
        if (seen.contains(row))
            return;
        seen.insert(row);
        out.write(row.toUtf8() + "\n");
        out.flush();
    }
    void watch(QAbstractButton *button) {
        if (!button || button->objectName().isEmpty() || button->property("_traceActive").toBool())
            return;
        button->setProperty("_traceActive", true);
        const auto name = button->objectName();
        note(name, "created");
        connect(button, &QAbstractButton::clicked, this, [this, name] { note(name, "clicked"); });
        connect(button, &QAbstractButton::pressed, this, [this, name] { note(name, "pressed"); });
        connect(button, &QAbstractButton::toggled, this, [this, name] { note(name, "toggled"); });
    }
    bool eventFilter(QObject *o, QEvent *e) override {
        switch (e->type()) {
        case QEvent::Polish:
        case QEvent::Show:
        case QEvent::EnabledChange:
            if (e->type() == QEvent::Show)
                if (auto *menu = qobject_cast<QMenu *>(o))
                    for (auto *action : menu->actions())
                        if (!action->isSeparator() && action->isVisible())
                            note(action->objectName(), "offered");
            if (auto *b = qobject_cast<QAbstractButton *>(o)) {
                watch(b);
                if (e->type() == QEvent::Show)
                    note(b->objectName(), "shown");
            }
            break;
        case QEvent::StyleChange:
            if (auto *button = qobject_cast<QAbstractButton *>(o);
                button && button->objectName() == "btnAlarm" && button->isHidden()) {
                const QString style = button->styleSheet();
                if (style.contains("tomato"))
                    note(button->objectName(), "alarmHighlight");
                else if (style.contains("palette(text)"))
                    note(button->objectName(), "alarmNormal");
                else if (style.contains("QPushButton:pressed"))
                    note(button->objectName(), "alarmStopped");
            }
            break;
        case QEvent::ActionAdded:
            if (auto *action = static_cast<QActionEvent *>(e)->action();
                action && !action->property("_actionTraced").toBool()) {
                action->setProperty("_actionTraced", true);
                connect(action, &QAction::triggered, this,
                        [this, action] { note(action->objectName(), "triggered"); });
            }
            break;
        default:
            break;
        }
        return false;
    }

  public:
    explicit Trace(QCoreApplication *app, const QString &dir) : QObject(app) {
        auto name = QFileInfo(app->applicationFilePath()).completeBaseName();
        out.setFileName(QDir(dir).filePath(name + "-" + QString::number(app->applicationPid()) + ".tsv"));
        if (out.open(QFile::NewOnly | QIODevice::WriteOnly))
            app->installEventFilter(this);
    }
};
void traceUi() {
    auto *app = QCoreApplication::instance();
    auto root = qEnvironmentVariable("TOFU6_UI_TRACE");
    if (app && QDir::isAbsolutePath(root) && QDir().mkpath(root))
        new Trace(app, root);
}
Q_COREAPP_STARTUP_FUNCTION(traceUi)
} // namespace
