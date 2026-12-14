package hub

import (
	"bytes"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
)

const number = "(0|[1-9][0-9]{0,5})"
const versionPattern = "v" + number + "[.]" + number + "[.]" + number

var firmwareVersion = regexp.MustCompile("^" + versionPattern + "$")
var x4Version = regexp.MustCompile("EPAPERHUB-FW-V1:xteink-x4:(" + versionPattern + ");")

func imageVersion(b []byte) string {
	// ESP-IDF app descriptor starts after the image and first segment headers.
	if len(b) < 144 || b[23] != 1 || !bytes.Equal(b[32:36], []byte{0x32, 0x54, 0xcd, 0xab}) ||
		string(bytes.TrimRight(b[80:112], "\x00")) != "epaper_hub_v1" {
		return ""
	}
	h := sha256.Sum256(b[:len(b)-32])
	if !bytes.Equal(h[:], b[len(b)-32:]) {
		return ""
	}
	return string(bytes.TrimRight(b[48:80], "\x00"))
}

func versionNumber(ver string) int64 {
	if !firmwareVersion.MatchString(ver) {
		return -1
	}
	var n int64
	for _, v := range strings.Split(ver[1:], ".") {
		i, _ := strconv.Atoi(v)
		n = n*1000000 + int64(i)
	}
	return n
}

type allocation struct {
	Model  string
	SHA256 string
}

// Caller holds s.releases. Keep claims even after unpublishing. Promoting a
// previously verified beta reuses the exact same allocation and image.
func (s *server) claimVersion(w http.ResponseWriter, model, version, hash string) bool {
	dir := filepath.Join(s.ota, "versions")
	file := filepath.Join(dir, version+".json")
	claim := allocation{model, hash}
	b, err := os.ReadFile(file)
	if err == nil {
		var prev allocation
		if json.Unmarshal(b, &prev) != nil || prev != claim {
			fail(w, 409, "固件版本号已被其他机型或镜像占用")
			return false
		}
		return true
	}
	if !errors.Is(err, os.ErrNotExist) {
		internalError(w, err)
		return false
	}
	if err = putJSON(file, claim); err != nil {
		internalError(w, err)
		return false
	}
	return true
}
