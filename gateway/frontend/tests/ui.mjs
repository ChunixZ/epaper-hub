// Local gateway serves the frontend. Intercept telemetry to exercise unusual states.
import assert from "node:assert/strict";
import { chromium } from "playwright-core";

const base = process.env.HUB_TEST_URL || "http://127.0.0.1:8080";
const launchOpts = {};
if (process.env.PW_EXECUTABLE_PATH) {
  launchOpts.executablePath = process.env.PW_EXECUTABLE_PATH;
} else if (process.env.PW_CHANNEL !== "none") {
  launchOpts.channel = process.env.PW_CHANNEL || "chrome";
}
const browser = await chromium.launch(launchOpts);
const errors = [];
try {
  for (const width of [390, 1280]) {
    const context = await browser.newContext({ viewport: { width, height: 844 } });
    const page = await context.newPage();
    page.setDefaultTimeout(5000);
    const picker = page.getByLabel("界面主题", { exact: true });
    async function checkTheme(choice, resolved) {
      await page.waitForFunction((scheme) => getComputedStyle(document.documentElement).colorScheme === scheme, resolved);
      assert.equal(await picker.inputValue(), choice);
      const { foreground, background } = await page.locator(".card:visible").first().evaluate((card) => {
        const style = getComputedStyle(card);
        const brightness = (color) => color.match(/\d+/g).slice(0, 3).reduce((sum, channel) => sum + Number(channel), 0) / 3;
        return { foreground: brightness(style.color), background: brightness(style.backgroundColor) };
      });
      assert(resolved === "dark" ? foreground > background + 100 : background > foreground + 100);
      assert.equal(await page.evaluate(() => document.body.scrollWidth), width);
    }
    await page.emulateMedia({ colorScheme: "dark" });
    page.on("pageerror", (e) => errors.push(e.message));
    const reply = (pattern, json) => page.route("**/api/" + pattern, (r) => r.fulfill({ json }));
    await reply("admin/devices", {
      devices: [
        { id: "xteink-x4", name: "X4", width: 480, height: 800, bat_pct: 0, fw_ver: "r3", last_seen: 123 },
      ],
    });
    await reply("admin/ota/xteink-x4", { latest: { release: 2 }, history: [] });
    await page.route("**/api/admin/overview", async (r) => {
      const data = await (await r.fetch()).json();
      await r.fulfill({ json: { ...data, latest_telemetry: null, device_token: "fixture-token" } });
    });
    await reply("admin/books", {books: [
      {id: "sample", title: "测试书 <b>原书</b>", size_bytes: 256, orig_ext: "EPUB", epub_original: true},
    ]});
    let permitted = [];
    await page.route("**/api/admin/x4-controls", (r) => {
      if (r.request().method() === "PUT") permitted = r.request().postDataJSON().ids;
      return r.fulfill({
        json: {
          ready: true,
          devices: [{ name: "书房灯", id: "fixture", enabled: permitted.length > 0, writable: true }],
        },
      });
    });
    let pushed = false;
    await page.route("**/api/admin/x4-dashboard/xteink-x4/push", (r) => {
      if (r.request().method() === "POST") pushed = true;
      return r.fulfill({ json: { online: true, state: pushed ? "sent" : "idle" } });
    });
    let config = { order: [], hidden: [], weather: true, refresh_on_open: false };
    await page.route("**/api/admin/x4-dashboard/xteink-x4", (r) => {
      if (r.request().method() === "PUT") config = r.request().postDataJSON();
      return r.fulfill({
        json: {
          config,
          hosts: [
            { id: 7, name: "NAS" },
            { id: 9, name: "Mac" },
          ],
        },
      });
    });
    await page.goto(base, { waitUntil: "networkidle" });
    await checkTheme("system", "dark");
    await page.emulateMedia({ colorScheme: "light" });
    await checkTheme("system", "light");
    await picker.selectOption("dark");
    await checkTheme("dark", "dark");
    await page.reload({ waitUntil: "networkidle" });
    await checkTheme("dark", "dark");
    const overview = page.locator("#page-overview");
    assert.match(await overview.innerText(), /设备领先/);
    assert.match(await overview.innerText(), /0%/);
    assert.equal(await overview.locator(".stat-val").first().textContent(), "—");
    assert(!(await overview.textContent()).includes("fixture-token"));
    await overview.getByText("设备配网", { exact: true }).click();
    await overview.getByText("显示令牌", { exact: true }).click();
    assert((await overview.innerText()).includes("fixture-token"));
    await overview.getByText(/布局演示/).click();
    await overview.locator("canvas").waitFor();
    const canvas = overview.locator("canvas");
    const pixels = await canvas.evaluate((c) => c.toDataURL());
    await picker.selectOption("light");
    await checkTheme("light", "light");
    assert.equal(await canvas.evaluate((c) => c.toDataURL()), pixels);
    await picker.selectOption("dark");
    await reply("admin/x4-study", {
      deck: "toefl",
      total: 4268,
      due: 17,
      new: 4000,
      known: 9,
      today: 12,
      last: 1784567321,
    });
    let frame = { minutes: 0, fit: "contain", wallpaper: "" };
    await page.route("**/api/admin/x4-frame", (r) => {
      if (r.request().method() === "PUT") frame = r.request().postDataJSON();
      return r.fulfill({ json: { config: frame, photos: [{ id: "mountain", title: "山与海" }] } });
    });
    for (const id of ["devices", "books", "mijia", "vocab", "photos", "ota", "lan", "ai", "modes", "overview"]) {
      if (width < 860) await page.locator(".mobile-nav").selectOption(id);
      else await page.locator('.nav [href="#' + id + '"]').click();
      await page.locator("#page-" + id).waitFor();
      if (id === "photos") {
        const area = page.getByRole("region", { name: "X4 电子相框" });
        await area.getByLabel("全屏轮播").selectOption("5");
        await area.getByLabel("画面适配").selectOption("cover");
        await area.getByLabel("待机壁纸").selectOption("mountain");
        await area.getByText("保存相框设置").click();
        await area.getByText(/已保存，请在 X4 相框页/).waitFor();
        assert.deepEqual(frame, { minutes: 5, fit: "cover", wallpaper: "mountain" });
      }
      if (id === "vocab") {
        const progress = page.getByRole("region", { name: "X4 学习进度" });
        await progress.getByText("9 / 3", { exact: true }).waitFor();
        assert((await progress.innerText()).includes("17 词"));
        await progress.getByText("刷新进度").click();
      }
      if (id === "mijia") {
        await page.getByText("X4 开关权限").click();
        const lamp = page.getByLabel("书房灯", { exact: true });
        assert(!(await lamp.isChecked()));
        await lamp.check();
        await page.getByText("保存 X4 权限").click();
        await page.getByText("操作成功", { exact: true }).waitFor();
        assert.deepEqual(permitted, ["fixture"]);
      }
      if (id === "books") {
        const shelf = page.getByRole("region", { name: "X4 无线书库" });
        await shelf.getByText("测试书 <b>原书</b>").waitFor();
        await shelf.getByLabel("搜索书名").fill("missing");
        await shelf.getByText("没有匹配的书名").waitFor();
        await shelf.getByLabel("搜索书名").fill("测试");
        await shelf.getByText(/原版 EPUB/).waitFor();
        const fonts = page.getByRole("region", { name: "X4 中文字体" });
        await fonts.getByText(/宋体 · NotoSerifSC/).waitFor();
        await fonts.getByText(/霞鹜文楷 · WenKaiSC/).waitFor();
      }
      if (id === "devices") {
        await page.getByLabel("查找设备").fill("missing");
        assert.equal(await page.getByText("编辑资料").count(), 0);
        await page.getByLabel("查找设备").fill("xteink");
        await page.getByText("编辑资料").click();
        const fields = { name: "书房阅读器", room: "书房", group: "阅读" };
        await page.getByLabel("显示名称").fill(fields.name);
        await page.getByLabel("房间", { exact: true }).fill(fields.room);
        await page.getByLabel("分组", { exact: true }).fill(fields.group);
        let saved;
        await page.route("**/api/admin/devices/xteink-x4/profile", (r) => {
          saved = r.request().postDataJSON();
          return r.fulfill({ json: { ok: true } });
        });
        await page.getByText("保存资料").click();
        await page.getByText("保存资料").waitFor({state:"hidden"});
        assert.deepEqual(saved, fields);
        await page.getByText("配置看板", { exact: true }).click();
        await page.getByLabel("上移 Mac").click();
        await page.getByRole("checkbox", { name: "NAS" }).uncheck();
        await page.getByLabel("顶部内容").selectOption("summary");
        await page.getByLabel("打开看板时").selectOption("auto");
        await page.getByLabel(/顶部便签/).fill("记得给花浇水");
        assert(await page.getByText("立即下发").isDisabled());
        const menu = page.getByRole("region", { name: "功能菜单" });
        await menu.getByLabel("上移 电子相框").click();
        await menu.getByLabel("每日晨报", { exact: true }).uncheck();
        await menu.getByLabel("打开菜单时默认选中").selectOption("photos");
        await page.getByText("保存看板").click();
        await page.getByText(/已保存，已连接/).waitFor();
        await page.getByText("立即下发").click();
        await page.getByText(/等待 X4 确认/).waitFor();
        assert.deepEqual(config, {
          menu: {
            order: ["brief", "dashboard", "calendar", "mijia", "photos", "words"],
            hidden: ["brief"],
            selected: "photos",
          },
          push: true,
          note: "记得给花浇水",
          order: [9, 7],
          hidden: [7],
          weather: false,
          refresh_on_open: true,
        });
      }
      assert.equal(await page.evaluate(() => document.body.scrollWidth), width);
    }
    assert(!(await overview.textContent()).includes("fixture-token"));
    await reply("admin/devices", { devices: [{id:"xteink-x4:desk", name:"书房", width:480, height:800}] });
    await reply("admin/x4-pairing", { enabled: true, readers: [] });
    await reply("admin/x4-pairing/desk", { device_id:"desk", device_token:"fixture-only" });
    await page.goto(base + "/?pair=1#devices");
    await page.getByText("编辑资料").click();
    const pairPanel = page.getByRole("region", { name:"独立配对" });
    await pairPanel.getByLabel("阅读器访问地址").fill("http://192.0.2.10:8080");
    const [download] = await Promise.all([page.waitForEvent("download"), pairPanel.getByText("下载配对配置").click()]);
    assert.equal(download.suggestedFilename(), "epaper-hub.json");
    const file = JSON.parse(await (await import("node:fs/promises")).readFile(await download.path(), "utf8"));
    assert.equal(file.device_token, "fixture-only");
    assert.equal(file.device_id, "desk");
    assert.equal(file.gateway_url, "http://192.0.2.10:8080");
    assert(!(await pairPanel.innerText()).includes("fixture-only"));
    assert.equal(await page.evaluate(() => document.body.scrollWidth), width);
    await page.route("**/api/admin/overview", (r) => r.fulfill({ status: 401, body: "401" }));
    await page.reload({ waitUntil: "networkidle" });
    await page.locator("input[name=password]").waitFor();
    await checkTheme("dark", "dark");
    await picker.selectOption("system");
    await checkTheme("system", "light");
    const secondTab = await context.newPage();
    await secondTab.route("**/api/**", (r) => r.fulfill({ status: 401 }));
    await secondTab.goto(base);
    await secondTab.getByLabel("界面主题").selectOption("dark");
    await checkTheme("dark", "dark");
    await secondTab.getByLabel("界面主题").selectOption("system");
    await checkTheme("system", "light");
    await secondTab.close();
    await page.route("**/api/v1/kiosk/snapshot", (r) =>
      r.fulfill({ json: { ts: 1000, mijia_logged_in: true, mijia: [{ name: "lamp", did: "1" }] } }),
    );
    await page.goto(base + "/kiosk?public=1", { waitUntil: "networkidle" });
    await checkTheme("dark", "dark");
    await picker.selectOption("light");
    await checkTheme("light", "light");
    assert.equal(await page.evaluate(() => localStorage.getItem("admin_theme")), "system");
    assert.equal(await page.locator(".ai-form").count(), 0);
    assert(await page.locator(".dev-card").isDisabled());
    await page.route("**/api/v1/kiosk/snapshot", (r) => r.abort());
    await page.clock.install();
    await page.reload({ waitUntil: "networkidle" });
    await checkTheme("light", "light");
    assert.match(await page.locator(".brand").innerText(), /连接中断/);
    await page.route("**/api/v1/kiosk/snapshot", (r) => r.fulfill({ status: 401 }));
    await page.clock.fastForward(16000);
    await page.getByText(/设备令牌无效/).waitFor();
    await page.addInitScript(() => {
      Object.defineProperty(window, "localStorage", { get() { throw new DOMException("Storage blocked", "SecurityError"); } });
    });
    await page.goto(base + "/kiosk?public=1");
    await checkTheme("dark", "dark");
    await picker.selectOption("light");
    await checkTheme("light", "light");
    await context.close();
    console.log(width + " px passed");
  }

  // Real cookie-session login/logout, zero unauthenticated burst, kiosk 401 unlock, and CSRF check.
  if (process.env.HUB_SKIP_AUTH_E2E !== "1") {
    const pw = "ui-e2e-pass-99";
    const setRes = await fetch(base + "/api/admin/secrets", {
      method: "PUT",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ admin_password: pw }),
    });
    assert.equal(setRes.status, 200);
    try {
      const authCtx = await browser.newContext({ viewport: { width: 1280, height: 844 } });
      const authPage = await authCtx.newPage();
      authPage.setDefaultTimeout(5000);
      authPage.on("pageerror", (e) => errors.push(e.message));

      // 1. Visiting locked admin page must NOT fire /api/admin/overview before login
      let overviewHits = 0;
      authPage.on("request", (req) => {
        if (req.url().includes("/api/admin/overview")) overviewHits += 1;
      });
      await authPage.goto(base, { waitUntil: "networkidle" });
      await authPage.locator("input[name=password]").waitFor();
      assert.equal(overviewHits, 0, "locked admin page should not burst /api/admin/overview");

      // 2. Wrong password shows error and stays locked
      await authPage.locator("input[name=password]").fill("wrong-password");
      await authPage.getByRole("button", { name: "登录" }).click();
      await authPage.locator('[role="alert"]').waitFor();
      assert.equal(overviewHits, 0);

      // 3. Correct password creates HttpOnly cookie session & loads overview
      await authPage.locator("input[name=password]").fill(pw);
      await authPage.getByRole("button", { name: "登录" }).click();
      await authPage.locator("#page-overview").waitFor();
      await authPage.getByRole("button", { name: "退出" }).waitFor();
      const cookies = await authCtx.cookies(base);
      const sess = cookies.find((c) => c.name === "epaper_session");
      assert(sess && sess.httpOnly && sess.sameSite === "Strict", "expected HttpOnly SameSite=Strict cookie");

      // 4. Reload keeps session without re-entering password
      await authPage.reload({ waitUntil: "networkidle" });
      await authPage.locator("#page-overview").waitFor();

      // 5. Logout clears cookie and locks admin page again
      await authPage.getByRole("button", { name: "退出" }).click();
      await authPage.locator("input[name=password]").waitFor();

      // 6. Kiosk inline unlock flow on 401 when not in public mode
      let kioskUnlocked = false;
      await authPage.route("**/api/v1/kiosk/snapshot", (r) => {
        if (!kioskUnlocked) return r.fulfill({ status: 401, body: "401" });
        return r.fulfill({ json: { ts: 1000, hosts: [], mijia: [], mijia_logged_in: false } });
      });
      await authPage.route("**/api/admin/login", async (r) => {
        kioskUnlocked = true;
        return r.continue();
      });
      await authPage.goto(base + "/kiosk", { waitUntil: "networkidle" });
      await authPage.getByText("看板需要身份验证").waitFor();
      await authPage.locator('input[name="secret"]').fill(pw);
      await authPage.getByRole("button", { name: "解锁看板" }).click();
      await authPage.getByText(/已同步/).waitFor();

      // 7. Cross-origin POST blocked with 403
      const csrfRes = await fetch(base + "/api/admin/logout", {
        method: "POST",
        headers: { Origin: "https://evil.example" },
      });
      assert.equal(csrfRes.status, 403);

      await authCtx.close();
      console.log("auth, cookie session, kiosk unlock and CSRF passed");
    } finally {
      await fetch(base + "/api/admin/secrets", {
        method: "PUT",
        headers: { "Content-Type": "application/json", "X-Admin-Password": pw },
        body: JSON.stringify({ admin_password: "" }),
      });
    }
  }
  assert.deepEqual(errors, []);
} finally {
  await browser.close();
}
