FROM node:22-bookworm-slim AS web
WORKDIR /web
COPY frontend/package*.json ./
RUN npm ci
COPY frontend/ ./
RUN npm run build

FROM golang:1.26-bookworm AS builder
WORKDIR /src
COPY go.mod go.sum ./
RUN go mod download
COPY cmd ./cmd
COPY internal ./internal
RUN CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o /hub ./cmd/hub

FROM python:3.12-slim
ENV PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1 EPAPER_DATA_DIR=/data
RUN apt-get update && apt-get install -y --no-install-recommends \
    ffmpeg flac fonts-wqy-microhei iputils-ping libjpeg62-turbo zlib1g \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
COPY backend ./backend
COPY --from=web /web/dist ./frontend/dist
COPY --from=builder /hub /usr/local/bin/epaper-hub
VOLUME ["/data"]
EXPOSE 8080
CMD ["epaper-hub"]
