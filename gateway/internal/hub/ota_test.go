package hub

import (
	"bytes"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/x509"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"fmt"
	"mime/multipart"
	"net/http/httptest"
	"testing"
)

func TestPublish(t *testing.T) {
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	der, _ := x509.MarshalPKIXPublicKey(&key.PublicKey)
	old := publicKey
	defer func() { publicKey = old }()
	publicKey = pem.EncodeToMemory(&pem.Block{Type: "PUBLIC KEY", Bytes: der})
	s := server{ota: t.TempDir()}
	image := make([]byte, 65536)
	image[0] = 0xe9
	image[12] = 5
	copy(image[100:], "CROSSPOINT-BOARD-V1:x4;EPAPERHUB-X4-OTA-V1:2;")
	m := manifest{"", channel, 2, len(image), digest(image), ""}
	h := sha256.Sum256(fmt.Appendf(nil, "%s\n2\n65536\n%s\n", channel, m.Hash))
	sig, _ := ecdsa.SignASN1(rand.Reader, key, h[:])
	m.Signature = hex.EncodeToString(sig)
	publish := func(target string, status int) {
		t.Helper()
		var b bytes.Buffer
		form := multipart.NewWriter(&b)
		f, _ := form.CreateFormFile("file", "x4.bin")
		f.Write(image)
		raw, _ := json.Marshal(m)
		form.WriteField("manifest", string(raw))
		form.WriteField("target", target)
		form.Close()
		req := httptest.NewRequest("POST", "/", &b)
		req.Header.Set("Content-Type", form.FormDataContentType())
		w := httptest.NewRecorder()
		s.publish(w, req)
		if w.Code != status {
			t.Fatalf("%s got %d want %d", target, w.Code, status)
		}
	}
	publish("beta", 200)
	image[42]++
	publish("latest", 400)
	image[42]--
	m.Release++
	publish("latest", 400)
	m.Release--
	publish("latest", 200)
	publish("latest", 409)
	for _, name := range []string{"latest", "beta", m.Hash + ".bin", "other.bin"} {
		req := httptest.NewRequest("GET", "/"+name, nil)
		req.SetPathValue("name", name)
		w := httptest.NewRecorder()
		s.x4Download(w, req)
		if name == "other.bin" {
			if w.Code != 404 {
				t.Fatal("unexpected image")
			}
			continue
		}
		if w.Code != 200 {
			t.Fatalf("%s %d", name, w.Code)
		}
		if name == m.Hash+".bin" && !bytes.Equal(w.Body.Bytes(), image) {
			t.Fatal("download changed")
		}
	}
}

func TestFirmwareAllocation(t *testing.T) {
	s := server{ota: t.TempDir()}
	w := httptest.NewRecorder()
	if !s.claimVersion(w, x4ID, "v0.9.5", "a") || !s.claimVersion(w, x4ID, "v0.9.5", "a") {
		t.Fatal("same image cannot be promoted")
	}
	if s.claimVersion(w, waveID, "v0.9.5", "a") || w.Code != 409 {
		t.Fatal("cross-model reuse")
	}
	if s.claimVersion(w, x4ID, "v0.9.5", "b") {
		t.Fatal("changed image reused firmware number")
	}
	if versionNumber("v0.9.10") <= versionNumber("v0.9.9") || versionNumber("v0.9.01") != -1 {
		t.Fatal("invalid numeric order")
	}
}
