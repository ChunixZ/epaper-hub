# 备份与回退

在部署目录先记下 `sudo docker compose images` 显示的镜像 ID，给运行中的镜像保留本地标签。停止容器后将整个 data 目录和现有 .env 备份到部署目录外。以下命令在树莓派上执行。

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

确认备份包含 gateway.db、.secret.key、媒体与 ota 子目录。密钥与数据库必须配套，备份限制访问。X4 发布私钥由开发机单独加密备份。

回退时暂停写入并停容器，将现有 data 移到新的留存位置，再从同一份备份恢复 data、Compose 文件和环境配置。用备份时保留的本地镜像作为服务的 image，执行 `sudo docker compose up -d --no-build`。核对健康检查、凭据解密、书库、OTA 清单后再开放设备访问。备份之后产生的数据需从留存副本另行核对。
