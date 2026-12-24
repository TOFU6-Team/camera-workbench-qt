# TOFU6指挥系统 · 电子地图

点「电子地图」可离线查看全球概览和本地影像。点击左下角「全球概览」缩小到第 3 级并保留当前位置，点击右侧「返回地图中心」恢复自定义中心和缩放级别。未设置时使用安装包默认中心。只有主动切换「坐标网格」时才显示带编号的网格。

## 地图显示范围

- 全球概览使用 NASA Earth Observatory 的 Blue Marble Next Generation 地形和海底地貌合成图，影像日期为 2004 年 8 月。可作大范围方位参考，不代表当前地貌、建筑、道路和边界。
- 客户端将等经纬度的概览图投影到 Web Mercator。源码自带 5,400 × 2,700 像素全球概览，Mac 交付版另含第 5、6 级的 5,120 张离线瓦片。离线查看不会向互联网查询设备位置。
- 在原包的第 3 至 8 级，每一级只有一张卫星图，无法铺满屏幕。客户端检测到这样的低级别后使用连续的全球概览。进入有细图的区域后优先显示当地影像。缺少某张细图时按坐标截取同一地点较低级别的影像，最多放大四级，再缺图就使用全球概览。切换影像来源时可能看到色差、年代差异和清晰度变化。
- 右侧显示「全球概览」「本地影像」「本地影像 · 放大」或「局部＋全球概览」。放大不会增加原始细节。没有当地高精度数据时，程序会限制继续放大，避免整个视图只剩几个像素。需要看清其他城市的街道和楼宇时，请导入相应地区的本地瓦片。

## 导入或切换本地图

1. 点左下角「打开地图目录…」，选择原安装目录 `MultiDevApp`、其父目录、`maparcgis` 或 `maparcgis/tiles`。也可选择自有 XYZ 瓦片根目录。文件结构为 `z/x/y.jpg`、`z/x/y.jpeg` 或 `z/x/y.png`，使用 Web Mercator，行号从北向南递增。
2. 软件将目录路径保存至当前用户的 `map/path`。首次进入电子地图、定位或主动读取地图中心时才访问此目录，普通监控启动不会枚举地图目录。路径未设置或已失效时，会在程序目录及其上三级目录内寻找原安装包。没有原包时仍可显示全球底图。
3. 更新瓦片后点「重新刷新地图」。原地图中心取自 `config/video_system.ini` 的 `MapCenter`，先经度后纬度。初始缩放取 `MapZoom`。本次安装包原始中心为东经 51.516312、北纬 25.275501，第 17 级。本地最高原生级别为第 15 级，第 16 至 19 级为放大显示。
4. 拖动平移。鼠标滚轮或触控板以指针为中心缩放。也可点击加减号，或在右侧填写经纬度并定位。已在档案填写坐标的设备可定位和查找，双击标记打开参数页。点「显示选择设备视频」会使用该设备的接入设置。

## 使用授权在线地图

1. 每次启动默认使用离线影像。点击「在线地图」，填写已获授权的 HTTPS 图源地址模板与署名，点「加载地图」才会请求瓦片。模板必须包含 `{z}`、`{x}` 和 `{y}`，例如 `https://tiles.example.invalid/{z}/{x}/{y}.png`。这是格式示例，不能用作图源。请使用 Web Mercator 的 XYZ 栅格瓦片，北侧行号从 0 开始。
2. 在线图与离线图共用坐标、设备标记、平移和缩放操作。图源能根据请求的瓦片编号推断浏览区域，定位设备也会改变该区域。客户端不向图源附加设备名称、IP 地址或设备密码。涉及敏感位置时请使用离线地图。
3. 署名显示在右侧。加载中的空缺区域会暂用离线影像。点「重新刷新地图」清空本次在线缓存并重取当前视野。点「离线地图」「全球概览」或「坐标网格」可中止剩余请求，清除本次在线地址和影像缓存。地址和署名不写入设置。
4. 加载出错会提示并切回离线地图。若当前位置只有低分辨率影像，显示级别将按本地覆盖范围下调。每张图最大 2 MiB，正方形，边长至多 1024 像素。支持 PNG、JPEG 和当前 Qt 可解码的 WebP。客户端不跟随重定向，不支持在地址中嵌入用户名与密码。

原版断网环境能看到「在线地图」入口，无法核实其图源及授权方式。本版提供通用 XYZ 接口，未内置图商地址和令牌。回归测试仅连接 `127.0.0.1` 上的临时 HTTP 服务，已验证模板校验、署名、自绘瓦片、设备标记、缩放、刷新、切换到网格及错误回退。尚未连接外部图源验证。

## 自定义中心

基本设置可保存经度、纬度与缩放级别，对应 `map/homeLongitude`、`map/homeLatitude`、`map/homeZoom`。经度范围为 ±180°，纬度范围为 ±85.051128°，级别为 2 至 20。重新打开地图或点击「返回地图中心」时优先使用这些值。清除自定义中心后恢复到安装目录配置或本地瓦片中心。没有本地瓦片时默认定位在经纬度 0° 和第 3 级。

## 来源和可复现构建

全球概览影像来自 [NASA Earth Observatory 的 Blue Marble Next Generation](https://science.nasa.gov/earth/earth-observatory/blue-marble-next-generation/base-topography-bathymetry/)。保留原有数据来源说明。仓库中的 [8 km 全球图](https://assets.science.nasa.gov/content/dam/science/esd/eo/images/bmng/bmng-topography-bathymetry/august/world.topo.bathy.200408.3x5400x2700.jpg)以原始 JPEG 存储，与项目代码的 MIT 许可分开。厂商地图、设备坐标和用户数据不随源码分发。

编译时直接包含小图，无需联网。若需增加中等缩放级别的清晰度，另取 [2 km 全球图](https://assets.science.nasa.gov/content/dam/science/esd/eo/images/bmng/bmng-topography-bathymetry/august/world.topo.bathy.200408.3x21600x10800.jpg)，保存为 `local/maps/overview21600x10800.jpg`，再执行下列命令。生成工具会核对源文件散列和尺寸，生成时需要约 1 GiB 以上可用内存，不覆盖已存在的数据库。

```sh
cmake -S . -B build -DTOFU_BUILD_EARTH_TOOL=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target earth_tiles
build/bin/earth_tiles local/maps/overview21600x10800.jpg local/maps/earth.mbtiles
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -R offline_map --output-on-failure
```

打包脚本随应用复制构建目录内的 `bin/earth.mbtiles`。客户端按 MBTiles 南起行号读取，和本地 XYZ 路径使用的行号相反。用 `build/bin/camera --map 28.656551 32.925012 3` 可复查原先只有一张图的位置。
