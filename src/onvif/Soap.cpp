#include "Soap.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QRandomGenerator>
#include <QXmlStreamReader>

namespace onvif {
namespace {
const QString device = "http://www.onvif.org/ver10/device/wsdl";
const QString media = "http://www.onvif.org/ver10/media/wsdl";
const QString soap = "http://www.w3.org/2003/05/soap-envelope";

QString methodName(Method method) {
    switch (method) {
    case Method::Device:
        return "GetDeviceInformation";
    case Method::Capabilities:
        return "GetCapabilities";
    case Method::Profiles:
        return "GetProfiles";
    case Method::Stream:
        return "GetStreamUri";
    }
    return {};
}

QString service(Method method) {
    return method == Method::Device || method == Method::Capabilities ? device : media;
}

// OASIS WS-Security UsernameToken Profile, PasswordDigest. Fresh nonce per request.
QString token(const QString &user, const QString &password) {
    if (user.isEmpty())
        return {};
    QByteArray nonce;
    for (int i = 0; i < 20; ++i)
        nonce.append(char(QRandomGenerator::system()->bounded(256)));
    const QString created = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    const QByteArray digest =
        QCryptographicHash::hash(nonce + created.toUtf8() + password.toUtf8(), QCryptographicHash::Sha1)
            .toBase64();
    return QString("<s:Header><wsse:Security s:mustUnderstand=\"1\" "
                   "xmlns:wsse=\"http://docs.oasis-open.org/wss/2004/01/"
                   "oasis-200401-wss-wssecurity-secext-1.0.xsd\" "
                   "xmlns:wsu=\"http://docs.oasis-open.org/wss/2004/01/"
                   "oasis-200401-wss-wssecurity-utility-1.0.xsd\">"
                   "<wsse:UsernameToken><wsse:Username>%1</wsse:Username>"
                   "<wsse:Password "
                   "Type=\"http://docs.oasis-open.org/wss/2004/01/"
                   "oasis-200401-wss-username-token-profile-1.0#PasswordDigest\">%2</wsse:Password>"
                   "<wsse:Nonce "
                   "EncodingType=\"http://docs.oasis-open.org/wss/2004/01/"
                   "oasis-200401-wss-soap-message-security-1.0#Base64Binary\">%3</wsse:Nonce>"
                   "<wsu:Created>%4</wsu:Created></wsse:UsernameToken></wsse:Security></s:Header>")
        .arg(user.toHtmlEscaped(), QString::fromLatin1(digest), QString::fromLatin1(nonce.toBase64()),
             created);
}
} // namespace

QString action(Method method) {
    return service(method) + "/" + methodName(method);
}

QByteArray envelope(Method method, const QString &username, const QString &password, const QString &profile) {
    QString fields;
    if (method == Method::Capabilities)
        fields = "<m:Category>Media</m:Category>";
    if (method == Method::Stream) {
        fields = "<m:StreamSetup><tt:Stream>RTP-Unicast</tt:Stream><tt:Transport>"
                 "<tt:Protocol>RTSP</tt:Protocol></tt:Transport></m:StreamSetup>"
                 "<m:ProfileToken>" +
                 profile.toHtmlEscaped() + "</m:ProfileToken>";
    }
    return QString("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                   "<s:Envelope xmlns:s=\"%1\" xmlns:m=\"%2\" xmlns:tt=\"http://www.onvif.org/ver10/schema\">"
                   "%3<s:Body><m:%4>%5</m:%4></s:Body></s:Envelope>")
        .arg(soap, service(method), token(username, password), methodName(method), fields)
        .toUtf8();
}

Response parse(Method method, const QByteArray &data) {
    Response result;
    auto reject = [](const QString &reason) {
        Response failed;
        failed.error = reason;
        return failed;
    };
    QXmlStreamReader xml(data);
    QStringList stack;
    QString text;
    bool found = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isDTD() || xml.isEntityReference() || stack.size() > 30)
            return reject("XML 格式不受支持");
        if (xml.isStartElement()) {
            stack.append(xml.name().toString());
            text.clear();
            if (stack.size() == 1 && (stack[0] != "Envelope" || xml.namespaceUri() != soap))
                return reject("需要 SOAP 1.2 回复");
            if (stack.size() < 3 || stack[1] != "Body")
                continue;
            if (stack.size() == 3) {
                if (stack[2] == "Fault")
                    return reject("设备返回 SOAP 故障，请检查服务、权限、账号与时间同步");
                if (found || stack[2] != methodName(method) + "Response" ||
                    xml.namespaceUri() != service(method))
                    return reject("回复与当前操作不符");
                found = true;
            }
            if (method == Method::Profiles && stack.size() == 4 && stack[3] == "Profiles") {
                const auto id = xml.attributes().value("token").toString();
                if (id.isEmpty() || id.size() > 512 || result.profiles.size() >= 256)
                    return reject("配置标识缺失或配置数量超限");
                Profile profile;
                profile.token = id;
                result.profiles.append(profile);
            }
        } else if (xml.isCharacters()) {
            text += xml.text();
            if (text.size() > 65536)
                return reject("回复字段过长");
        } else if (xml.isEndElement() && !stack.isEmpty()) {
            const QString key = stack.last();
            const QString value = text.trimmed();
            if (found && stack.size() >= 4 && stack[1] == "Body") {
                if (method == Method::Device && stack.size() == 4)
                    result.info.insert(key, value.left(256));
                if (method == Method::Capabilities && stack.size() == 6 && stack[3] == "Capabilities" &&
                    stack[4] == "Media" && key == "XAddr")
                    result.endpoint = value;
                if (method == Method::Stream && stack.size() == 5 && stack[3] == "MediaUri" && key == "Uri")
                    result.stream = value;
                if (method == Method::Profiles && !result.profiles.isEmpty() && stack[3] == "Profiles") {
                    Profile &p = result.profiles.last();
                    if (stack.size() == 5 && (key == "VideoSourceConfiguration" || key == "VideoEncoderConfiguration"))
                        p.video = true;
                    if (stack.size() == 5 && (key == "AudioSourceConfiguration" || key == "AudioEncoderConfiguration"))
                        p.audio = true;
                    if (stack.size() == 5 && key == "Name")
                        p.name = value.left(128);
                    if (stack.size() > 5 && stack[4] == "VideoEncoderConfiguration") {
                        if (key == "Encoding")
                            p.codec = value;
                        if (key == "Width")
                            p.width = value;
                        if (key == "Height")
                            p.height = value;
                        if (key == "FrameRateLimit")
                            p.rate = value;
                        if (key == "BitrateLimit")
                            p.bitrate = value;
                    }
                }
            }
            stack.removeLast();
            text.clear();
        }
    }
    if (xml.hasError() || !found)
        return reject("回复缺失或 XML 解析失败");
    return result;
}

bool permitted(const QUrl &device, const QUrl &other, bool video, bool allowPort) {
    if (!other.isValid() || other.host().isEmpty() || other.host() != device.host() ||
        !other.userInfo().isEmpty() || other.hasFragment() || other.port(1) <= 0)
        return false;
    if (video)
        return other.scheme() == "rtsp" || other.scheme() == "rtsps";
    const int fallback = device.scheme() == "https" ? 443 : 80;
    return other.scheme() == device.scheme() && (allowPort || other.port(fallback) == device.port(fallback));
}
} // namespace onvif
