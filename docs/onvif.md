# ONVIF 单台设备查询

已知 IP 时，打开「系统设置 → ONVIF」，填写一台已授权相机的 IPv4 地址。默认设备服务地址使用 HTTP、端口 80 和路径 `/onvif/device_service`。请按设备实际配置填写端口和路径，支持 HTTPS 的设备建议开启 HTTPS 并配置信任证书。设备专用的 8888、8089 接口和 ONVIF 入口需分别确认。

## 从监控页搜索

点「搜索设备」，选择获准使用的网卡，再点「开始搜索」。程序发送一次不含账号的 WS-Discovery Probe，组播范围为当前网络，等待 3.5 秒。仅接受关联本次消息、服务地址与应答来源 IP 一致的 HTTP(S) 地址。选中一台后，点「ONVIF 取流」带入设备服务地址。设备禁用发现、跨网段或不支持 ONVIF 时，请直接填写已知 IP。

点「自动取流」将依次完成以下四步，使用第一条视频配置并送到当前预览通道。需要其他配置时，逐步选择。自动取流跳过纯音频配置。切换账号、设备或视频配置后，请重新获取流地址。离开此页会取消尚未完成的自动预览。

## 操作步骤

1. 设备允许公开读取时将两项账号信息留空。需要验证时输入该设备的 ONVIF 用户名和密码。客户端使用 [OASIS UsernameToken Profile](https://docs.oasis-open.org/wss-m/wss/v1.1.1/os/wss-UsernameTokenProfile-v1.1.1-os.html) 中的 PasswordDigest 形式，每个请求生成新的随机数和 UTC 时间戳。设备与客户端时钟应保持同步。
2. 点击「查询设备」，程序依次执行 GetDeviceInformation、GetCapabilities 和 GetProfiles。页面列出设备厂商、型号、固件、序列号、硬件标识及各视频配置的名称、标识、编码、分辨率、帧率与码率上限。空白表示设备未提供该字段。可参照 [ONVIF 设备信息测试](https://www.onvif.org/wp-content/uploads/2017/02/ONVIF_Base_Test_Specification_17.01.pdf#page=180)。
3. 选中一行，点击「获取流地址」，程序用该配置的 token 发送 GetStreamUri，申请 RTP 单播的 RTSP 地址。配置与取流的标准测试见 [ONVIF Media Configuration Device Test](https://www.onvif.org/wp-content/uploads/2024/08/ONVIF_Media_Configuration_Device_Test_Specification_24.06.pdf)。设备返回的流地址会移除用户信息，路径或查询参数仍可能含临时令牌，请勿公开。
4. 选择「送到视频监看」后，在当前通道直接预览。只有明确勾选「将本次账号用于同一设备的 RTSP 预览」，才会将当前用户名、密码加入交给本机预览控件的地址。若两套账号不同，请在视频页面单独输入正确地址。完成后停止通道，再点「取消并清除」。

## 范围与限制

- 支持 SOAP 1.2、ONVIF Media 1、匿名或 WS-Security UsernameToken。仅支持 HTTP Digest、Media 2 或专用认证的设备可能无法连接。当前仅查询配置，不向设备写入设置。
- 除手动发起的组播发现外，服务查询只连接所选 IPv4，禁用代理及重定向。媒体服务必须同 IP、同协议、同端口。若相机明确将 Media 服务分配到同 IP 的另一个端口，可以手动允许。仅接收同 IP 的 RTSP 或 RTSPS 地址。返回主机名、其他 IP 或 0.0.0.0 时停止。
- 单次请求限时 9 秒，单次响应上限 2 MiB。不会关闭 TLS 证书验证。认证摘要不能代替传输加密，请在可信网络使用。更改主机、协议、端口或路径会清空账号，应用不将凭据保存到配置文件。

## 自测

`OnvifPage::selfTest()` 在 127.0.0.1 的临时端口启动模拟设备，使用运行时生成的合成密码，分别走手动和自动取流，验证四个 SOAP 请求、XML 转义、未传出明文密码、配置与流地址解析，以及拒绝其他设备地址。测试只把合成 RTSP 地址传给本地信号接收器，不建立视频连接。真实设备支持的服务路径、证书、账号权限和兼容性需另行验证。
