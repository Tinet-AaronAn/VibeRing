# 微雪 1.75C v2.5.0：多张唤醒照片

微雪启用 2 MiB `resources` 后，最多保留最近 **4 张 USB 照片**。如果工作台同步了一张不同的主照片，它可与这 4 张一起轮换。StopWatch、旧分区表、未通过硬件检查的微雪仍按单张工作。不要仅凭版本号判断容量，先查 `info`。

## USB 操作

在仓库根目录执行。将 `PORT` 换成实际串口，例如 `COM3` 或 `/dev/cu.usbmodem101`。手表须已在表上或通过 USB 初始化。

```sh
uv run --locked python -m bridge photo PORT info
uv run --locked python -m bridge photo PORT set a.jpg b.png c.webp
uv run --locked python -m bridge photo PORT set d.jpg
uv run --locked python -m bridge photo PORT clear
```

- `info` 的 `轮换 3/4 张` 表示当前有 3 张；单张设备显示 `0/1` 或 `1/1`。云端主图在位时容量包含它，可显示 `5/5`。数量来自已提交的目录，历史照片在实际读取时校验，损坏项会在本次运行中跳过。
- `set` 每次接受 1–4 个文件，依次提交，最后一张先显示。`a b c` 上传后，主动唤醒依次显示 `c → b → a → c`。再上传 `d` 后从 `d` 开始；超出容量淘汰最早的 USB 照片。按转换后内容的 CRC32 去重。旧设备拒绝批量操作，单文件命令保持可用。
- 每个文件独立提交，中途失败不会撤销前面成功的照片。文件须为静态 JPEG、PNG、WebP，不超过 8 MiB，宽高各为 256–4096 像素。桌面工具居中裁切、缩放并转换为 466×466 RGB565LE。
- 在「设置 → 显示 → 唤醒照片」开启后，每次主动唤醒显示 2 秒，可按键或触摸跳过。自动消息唤醒不推进轮换。重启或新照片提交后从主照片开始。
- `clear` 清除手表上的主照片和全部轮换照片，不删除工作台照片。当前连接的待同步请求会取消；下次重新连接时，工作台仍可能重新下发主照片。要移交设备，请先确认云端解绑成功，再清除本地 USB 身份。照片未加密，USB 照片操作不验证电脑密钥，请勿使用敏感图片。

## 可选的唤醒表盘

先设置照片，再使用有权使用的 TTF/OTF 字体和浅色透明 PNG 图标。电脑只发送 `0123456789:` 的 20×32 字模和 32×32 图标，不发送原始字体文件。设置后，手表完成校时才在唤醒照片下部显示图标和北京时间；任务表盘和操作提示不变。

```sh
uv run --locked python -m bridge wake-dial PORT set digits.ttf icon.png
uv run --locked python -m bridge wake-dial PORT clear
```

`wake-dial clear` 只删除时钟资源。`photo clear` 或解绑清除全部照片时也会删除时钟。时钟掩码为固定长度 2016 字节，存放在 `resources` 第一张照片像素之外的 `0x70000` 独立扇区。写入先校验 CRC32，最后提交格式标记；写入中断或校验失败则只显示原照片。

## 存储和断电恢复

`spiffs` 的两份 512 KiB 主槽保留 v1 的 64 字节头、434312 字节像素和原有 CRC。新固件在像素之后写入 52 字节目录，记录主照片来源、主图 CRC、历史槽索引及 CRC，并校验目录本身。所有内容回读通过后，最后发布主槽头。旧固件可照常读取主图，写入时会擦掉对应目录。

`resources` 分成四个 512 KiB 槽。仅当被替换的主图有有效目录且明确来自 USB 时，才把它复制到未引用的槽。USB 主图最多引用三个历史槽，余下一槽用于下次提交；云端主图不会被复制，因此可引用全部四槽。目录缺失、损坏、来源不明或旧版本写入的主图都不归档。不得扫描分区残留数据来恢复照片。轮换只读 Flash，`activeCrc()` 始终返回主图 CRC，不随画面变化。

扩展模式清除时，先在 `resources` 最后一个独立扇区写入清除标记，再擦除双主槽和全部扩展数据，最后撤销标记。若中途掉电，启动时发现标记会先重试清除，不加载旧照片。无扩展分区时沿用 v1 双槽头清除逻辑。设备返回清除失败时请重试，确认成功后再移交。

## 固件接入

1. 微雪真机在 `photo::begin()` 前执行 `wsstore::begin()`。仅使用 `wsstore::partition(wsstore::Region::Resources)` 返回的、大小恰好为 `0x200000` 的分区。
2. 主动唤醒条件使用 `interaction && values[WakePhoto] && photo::prepareWake()`，成功后 `wakeSplash.start(millis())`。逐帧绘制仍用 `photo::ready()` 和 `photo::pixels()`。
3. 旧 `photoBegin`、`photoChunk`、`photoCommit`、`photoAbort`、`photoClear` 消息无需变化。`photoInfo` 增加无符号整数 `count` 和 `capacity`，分别来自 `photo::count()` 和 `photo::capacity()`。云端同步经 `photo::Sync` 显式标记 `Source::Cloud`。
4. 用户清除、云端解绑、撤权及 USB `unpair` 都要调用 `photo::clear()`。它会取消上传、清空显示缓存并返回擦除结果。解绑时跳过当前首屏、重置同步；USB 移交操作必须在清除成功后才能确认完成。不要将普通断线视作解绑。
