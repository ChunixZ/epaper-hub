# 部署树莓派网关

升级已有环境前先做[一致性备份](backup-restore.md)。确认设备未在下载固件。以下示例从仓库根目录同步到树莓派，保留部署端的 data 和 .env。请把示例中的 SSH 用户与主机名替换为自己的部署设置。

```sh
deploy_host=deploy@epaper-hub.local
ssh "$deploy_host" 'mkdir -p ~/epaper-hub/gateway'
rsync -av --exclude data/ --exclude .env --exclude .venv/ --exclude node_modules/ --exclude dist/ --exclude __pycache__/ gateway/ "$deploy_host:epaper-hub/gateway/"
ssh "$deploy_host" 'cd ~/epaper-hub/gateway && sudo docker compose build && sudo docker compose up -d && sudo docker compose ps'
curl --fail http://epaper-hub.local:8080/api/v1/health
```

Compose 使用 `EPAPER_PORT`，默认 8080。启动时 Python 完成初始采集后才能响应健康检查。异常时运行 `sudo docker compose logs --tail=100 epaper-hub`。仅在可信网络开放。检查管理页、全屏看板、设备登记、原有书库、米家登录及两种固件的发布信息。使用同一台设备复测快照与检查更新，避免在切换窗口写入固件。
