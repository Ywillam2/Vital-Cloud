# 搬到云服务器要改什么（中期/答辩前再看）

现在是本机跑通阶段（Mosquitto、vital-cloud、MySQL 都在自己电脑上）。等要体现“云端部署”时，整套东西原样搬到一台云服务器上，**代码不用改**，改的是地址和账号。

## 1. 选机器

2 核 2G / 2 核 4G 的轻量应用服务器就够（阿里云、腾讯云的学生机）。系统推荐 Ubuntu 22.04 LTS；如果不想碰 Linux，Windows Server 也能跑（镜像贵一档，2G 内存吃紧，建议 4G）。

安全组 / 防火墙放行入站：

| 端口 | 用途 | 对谁开放 |
|---|---|---|
| 1883 | MQTT（设备与后端连接） | 公网（**开了账号鉴权再放**） |
| 9001 | MQTT over WebSocket（以后网页看板直连用） | 公网（可选） |
| 8080 | HTTP 查询接口 | 公网（或只给 Nginx 本机反代） |
| 80 / 443 | Nginx 反代到 8080 | 公网 |
| 3306 | MySQL | **只开 127.0.0.1，不要对公网** |

## 2. 服务端装什么

Ubuntu 上：

```bash
sudo apt update
sudo apt install -y mosquitto mosquitto-clients mysql-server

# MySQL 建库建表
sudo mysql < sql/schema.sql
# 建业务账号（把 create_user.sql 里的 'vital'@'localhost' 改成 'vital'@'%' 或保持 localhost 都行，因为后端和 MySQL 在同一台机器）
sudo mysql < sql/create_user.sql

# Mosquitto：把 broker/mosquitto.auth.conf 和 aclfile 放到 /etc/mosquitto/ 下，生成密码文件
sudo mosquitto_passwd -c /etc/mosquitto/passwd backend
sudo mosquitto_passwd /etc/mosquitto/passwd device001
sudo cp broker/aclfile /etc/mosquitto/aclfile
sudo cp broker/mosquitto.auth.conf /etc/mosquitto/conf.d/vital.conf
sudo systemctl restart mosquitto
```

说明：Linux 上给在线安装器装的 Qt 同样不带 QMYSQL 插件。两条路：装 unixODBC + MySQL ODBC 驱动，`mysql.driver` 写 `QODBC`；或者自己编译 QMYSQL 插件。嫌麻烦就直接买 Windows Server 的机器，把本机的构建产物打包放上去（`windeployqt vital-cloud.exe` 会自动带齐 Qt 的 dll 和插件）。

## 3. 编译并让后端常驻

在服务器上装 Qt 6（Qt Online Installer 或 `aqtinstall`），装上 Qt MQTT 模块，然后：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/opt/Qt/6.10.0/gcc_64
cmake --build build -j
# 产物：build/bin/vital-cloud
```

用 systemd 托管（示例 `/etc/systemd/system/vital-cloud.service`）：

```ini
[Unit]
Description=vital-cloud MQTT ingest and HTTP API
After=network.target mysql.service mosquitto.service

[Service]
WorkingDirectory=/opt/vital-cloud
ExecStart=/opt/vital-cloud/vital-cloud --config /opt/vital-cloud/config.json
Restart=always
RestartSec=5

[Install]
WantedBy=multi-user.target
```

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now vital-cloud
journalctl -u vital-cloud -f        # 看日志
```

`config.json` 里把 `mysql.host` 写成 `127.0.0.1`（同机），`mqtt.host` 跑在同一台上就写 `127.0.0.1`、用 `backend` 账号；`http.host` 写 `127.0.0.1`，由 Nginx 反代出去：

```nginx
server {
    listen 80;
    server_name 你的域名或公网IP;

    location /api/ {
        proxy_pass http://127.0.0.1:8080;
        proxy_set_header Host $host;
    }
}
```

## 4. 客户端要改的三处

1. **设备固件**：MQTT 服务器地址从“电脑的局域网 IP”改成“服务器公网 IP”，端口仍是 1883；账号 `device001`。
2. **云端 config.json**：`mysql.host` / `mqtt.host` 改成服务器上的地址（同机就 127.0.0.1）。
3. **模拟器**：`vital-sim.exe --host 服务器公网IP --port 1883 --user device001 --pass 密码`。

## 5. 公网安全（论文里能写“设备鉴权与主题路由”）

- 关闭匿名（`allow_anonymous false`），每个设备一个账号，ACL 限定设备只能写自己的 `vital/<id>/up`。
- 后端账号只读 `vital/+/up`、只写 `alert/+/notify`。
- MySQL 只听 127.0.0.1 / 安全组不放行 3306。
- 有余力再加 8883 端口 + TLS（Mosquitto 配 `cafile/certfile/keyfile`，设备端和 Qt 的 `QMqttClient::connectToHostEncrypted()` 对应）。
