# 备份与回退

## 1. 自动在线备份（推荐）

网关内置每日北京时间 `03:15` 自动在线备份（[backup_svc.py](../../gateway/backend/backup_svc.py)），使用 SQLite Online Backup API 在不停机的情况下生成一致性快照，打包存入 `data/backups/epaper-backup-YYYYMMDD-HHMMSS-*.tar.gz`（目录 `0700`、归档 `0600`，默认滚动保留最近 7 份）。归档内容包含：

- `gateway.db`（经过一致性快照与校验的 SQLite 数据库）
- `.secret.key`（Fernet 加密密钥，与数据库必须配套保留）
- `ota/` 版本台账与签名清单元数据

也可以在管理后台「**固件与诊断 → 自动快照备份**」点击「立即备份」，或在终端调用：

```sh
# 手动触发在线备份
curl -sS -X POST http://192.168.2.4:8080/api/admin/backups/run

# 一键体检（检查健康、哈希资源、台账一致性、备份时效、设备电量与树莓派磁盘）
python3 tools/release.py doctor --host pi --gateway http://192.168.2.4:8080
```

X4 发布私钥由开发机单独加密备份在 `~/.ssh/backup/ota-signing-key.pem`（`0600`），不随网关备份分发。

## 2. 校验与恢复备份

使用 [release.py](../../tools/release.py) 先在本地校验归档安全性（防路径穿越）和 SQLite `PRAGMA quick_check`：

```sh
# 仅校验备份包（默认不修改线上）
python3 tools/release.py restore ./epaper-backup-20261227-031500.tar.gz

# 确认无误后在树莓派执行安全回退（会自动先留存当前 gateway.db 与 .secret.key）
python3 tools/release.py restore ./epaper-backup-20261227-031500.tar.gz --apply --host pi --gateway http://192.168.2.4:8080
```

## 3. 完整停机镜像级冷备与回退

如需同时留存整份媒体目录（电子书、照片、字体）与运行中 Docker 镜像标签，在树莓派部署目录执行：

```sh
set -eu
backup=$(mktemp -d "$HOME/epaper-backup.XXXXXXXX")
sudo docker image tag "$(sudo docker compose images -q epaper-hub)" "epaper-hub:$(basename "$backup")"
sudo docker compose stop
trap 'sudo docker compose start' EXIT
sudo cp -a data "$backup/"
if [ -f .env ]; then sudo cp -a .env "$backup/"; fi
sudo cp -a docker-compose.yml "$backup/"
sudo docker compose start
trap - EXIT
echo "$backup"
```

镜像回退时停容器，将 `docker-compose.yml` 切换至部署前自动保留的 `epaper-epaper-hub:before-YYYYMMDD` 标签并执行 `sudo docker compose up -d --no-build`，随后运行 `python3 tools/release.py doctor --host pi` 核对健康检查、凭据解密、书库与 OTA 清单。
