#include "CameraTools.h"
#include "DeviceWire.h"
#include <QtWidgets>

using CameraWire::Pod;

void CameraTools::makePodDialog() {
    pod = new QDialog(panel);
    pod->setObjectName("podSettings");
    pod->setWindowTitle("光电吊舱");
    pod->setMinimumWidth(422);
    auto *body = new QVBoxLayout(pod);
    body->setContentsMargins(20, 16, 20, 16);
    body->setSpacing(12);
    body->addWidget(podIdentity = new QLabel);
    auto *hint = new QLabel("仅用于兼容的吊舱。各项单独确认后发送，所选值不代表实际状态。");
    hint->setWordWrap(true);
    body->addWidget(hint);
    body->addWidget(podFields = new QWidget);
    auto *grid = new QGridLayout(podFields);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(8);
    grid->setHorizontalSpacing(12);
    grid->setColumnStretch(1, 1);
    auto *reverse = new QCheckBox("反向航向角");
    reverse->setObjectName("podReversed");
    auto row = [this, grid, reverse](int i, Pod op, const QString &name, const QString &title,
                                     const QStringList &options, double low = 0., double high = 0.) {
        grid->addWidget(new QLabel(title), i, 0);
        auto *apply = new QPushButton("应用");
        apply->setObjectName("podSet" + name);
        apply->setAutoDefault(false);
        apply->setMinimumWidth(66);
        grid->addWidget(apply, i, 2);
        QComboBox *select = nullptr;
        QLineEdit *field = nullptr;
        if (!options.isEmpty()) {
            select = new QComboBox;
            select->setObjectName("pod" + name);
            select->setPlaceholderText("请选择");
            select->addItems(options);
            select->setCurrentIndex(-1);
            grid->addWidget(select, i, 1);
        } else {
            field = new QLineEdit;
            field->setObjectName("pod" + name);
            field->setPlaceholderText(QString("%1 至 %2").arg(low).arg(high));
            auto *check = new QDoubleValidator(low, high, 2, field);
            check->setNotation(QDoubleValidator::StandardNotation);
            auto locale = QLocale::c();
            locale.setNumberOptions(QLocale::RejectGroupSeparator);
            check->setLocale(locale);
            field->setValidator(check);
            grid->addWidget(field, i, 1);
            connect(field, &QLineEdit::returnPressed, apply, &QPushButton::click);
        }
        connect(apply, &QPushButton::clicked, this, [this, select, field, op, title, reverse] {
            if (!enabled || busy() || !pod->isVisible())
                return;
            if (select && select->currentIndex() < 0) {
                podStatus->setText("请先选择" + title);
                return;
            }
            if (field && !field->hasAcceptableInput()) {
                podStatus->setText("请输入" + field->placeholderText() + " 的数值，最多两位小数。");
                return;
            }
            const int value = select ? select->currentIndex() : qRound(field->text().toDouble() * 100);
            const auto bytes = CameraWire::podCommand(ptzId, lensId, op, value, reverse->isChecked());
            if (bytes.isEmpty()) {
                podStatus->setText("设备地址或设定值无效。");
                return;
            }
            QString setting = title + "  " + (select ? select->currentText() : field->text());
            if (op == Pod::Heading)
                setting += reverse->isChecked() ? "（反向）" : "（正向）";
            const bool motion = op == Pod::Heading || op == Pod::Pitch || op == Pod::Work;
            const auto warning = motion ? "可能改变云台姿态，请先确认设备限位、周围空间和现场停机条件。"
                                        : "将改变镜头或图像设置，请核实设备兼容性和有效范围。";
            if (!confirm(setting + "\n" + warning))
                return;
            label = setting + " ";
            podStatus->setText(label + "等待应答…");
            active = PodSetting;
            dispatch(0x0D0C, bytes);
        });
    };
    row(0, Pod::Work, "Mode", "工作模式", {"跟随模式", "锁定模式"});
    row(1, Pod::Color, "Color", "伪彩模式", {"黑热模式", "白热模式", "红热模式", "蓝热模式"});
    row(2, Pod::Zoom, "Zoom", "数字变倍", {"1×", "2×", "4×", "6×", "8×"});
    row(3, Pod::Ratio, "Ratio", "焦距倍率（×）", {}, 0.01, 655.35);
    row(4, Pod::Heading, "Heading", "航向角度（°）", {}, -180, 359.99);
    row(5, Pod::Pitch, "Pitch", "俯仰角度（°）", {}, -90, 90);
    grid->addWidget(reverse, 6, 1, 1, 2);
    body->addWidget(podStatus = new QLabel);
    podStatus->setObjectName("podStatus");
    podStatus->setWordWrap(true);
    podStatus->setTextFormat(Qt::PlainText);
    podStatus->setMinimumHeight(podStatus->fontMetrics().lineSpacing() * 2 + 6);
    auto *close = new QPushButton("关闭");
    close->setObjectName("podClose");
    close->setAutoDefault(false);
    body->addWidget(close, 0, Qt::AlignRight);
    connect(close, &QPushButton::clicked, pod, &QDialog::reject);
    connect(podButton, &QPushButton::clicked, this, [this, reverse] {
        if (!enabled || busy())
            return;
        for (auto *combo : podFields->findChildren<QComboBox *>())
            combo->setCurrentIndex(-1);
        for (auto *edit : podFields->findChildren<QLineEdit *>())
            edit->clear();
        reverse->setChecked(false);
        podIdentity->setText(QString("%1　云台 %2　镜头 %3").arg(address).arg(ptzId).arg(lensId));
        podStatus->setText("请按设备规格设置角度与倍率，发送前核对航向方向。");
        pod->open();
    });
}
