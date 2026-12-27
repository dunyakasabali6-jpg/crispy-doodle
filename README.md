# Padre Terminal 1.2

`trade.padre.gg` için 2 çekirdek / 4 GB'lık makinelere göre ayarlanmış hafif kurulum.

## Hangisini kullanacaksın?

| Giriş yöntemin | Kullan |
|---|---|
| Google | `PadreTerminal.exe` (Google girişini uygulama içindeki popup'ta tamamlar) |
| Phantom, MetaMask | `edge-app\PadreEdge.cmd` (gerçek Edge, ayrı profil) |
| Telegram | `PadreTerminal.exe` ya da MSI |

Google girişini `PadreTerminal.exe` uygulama içindeki popup'ta tamamlar. Phantom/MetaMask tarayıcı eklentisi
istediği için bunları `PadreEdge.cmd` profiline kur; yalnızca resmî eklentiyi kullan.

## GitHub Actions ile derleme

1. Bu klasörün **içindekileri** (`.github` dahil) private bir reponun köküne, `main` dalına yükle.
2. Actions → **Build Padre Terminal (Windows x64)** → Run workflow (`main`'e her push'ta da çalışır).
3. `PadreTerminal-Windows-x64` artifact'ını indir: `PadreTerminal-portable\` klasörü ve `PadreTerminal-x64.msi`.
   MSI yalnızca uygulamayı (Telegram yolu) kurar.
4. İndirdiğin zip'i **açmadan önce**: sağ tık → Özellikler → "Engellemeyi kaldır".

## Cookie dosyası

`PadreTerminal.exe` ile **aynı klasörde** `cookies.txt` veya `cookies.json` varsa uygulama açılışta bu
cookie'leri WebView2 oturumuna ekler. `cookies.txt` Netscape biçimini, JSON ise aşağıdaki yapıyı kabul eder:

Otomatik arama çalışmazsa `cookies.txt` veya `.json` dosyasını **PadreTerminal.exe'nin üzerine sürükleyip
bırakın**. Uygulama dosya yolunu kullanır ve cookie'leri WebView2 profilinde kalıcı olarak kaydeder.

```json
{
  "cookies": [
    {
      "domain": "trade.padre.gg",
      "name": "terminal-signedIn",
      "value": "1",
      "path": "/",
      "secure": true,
      "httpOnly": false,
      "session": false,
      "expirationDate": 1829928438,
      "sameSite": "lax"
    }
  ]
}
```

Cookie değerleri loglara yazılmaz. Dosya bulunamazsa normal oturum açılır.

JSON dosyasındaki `localStorage` nesnesi de uygulama içindeki `trade.padre.gg` origin'ine
uygulama script'leri çalışmadan önce yazılır. Böylece Firebase SDK, kaydedilmiş `firebase:authUser`
bilgisindeki refresh token'ı kullanarak access token'ı yenileyebilir.

## Edge yolu

- `edge-app\PadreEdge.cmd` dosyasını çalıştır. Masaüstü kısayolu: sağ tık → Daha fazla seçenek göster → Gönder → Masaüstü.
- Takılma/yavaşlık olursa: Padre pencerelerini kapat, `PadreEdge.cmd eco` ile aç.
- İsteğe bağlı performans eklentisi (bir kere): `PadreEdge-EXTENSIONS.cmd` → Geliştirici modu →
  "Paketlenmemiş öğe yükle" → `extension\` klasörü. Bu klasörü sonradan taşıma ya da silme.

## Uygulama anahtarları (`PadreTerminal.exe`)

| Anahtar | Ne zaman |
|---|---|
| `--safe` | Sorun ayıklama: bayrak, sayfa yaması ve istek engelleme yok |
| `--no-eco` | Takılma/yavaşlık olursa (EcoQoS kısıtlaması kapalı) |
| `--devtools` | F12 açık |
| `--allow-host=a.com,b.com` | Giriş penceresi engellenirse (engellenen adres log'da yazar) |
| `--extra-args=--js-flags=--max-old-space-size=512` | Sayfa sürekli çökerse |

Log: `%LOCALAPPDATA%\PadreTerminal\log.txt`

## Smart App Control

`PadreTerminal.exe` ve MSI imzasız: SAC "zorlama" modundaysa engellenir. O durumda Edge yolunu kullan.
`.cmd` de engellenirse kısayolu elle oluştur (Masaüstü → Yeni → Kısayol); `KULLANICI` yerine kendi Windows
kullanıcı adını yaz:

```
"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe" --user-data-dir="C:\Users\KULLANICI\AppData\Local\PadreEdge" --app=https://trade.padre.gg/ --js-flags=--max-old-space-size=384 --disable-background-networking --no-first-run
```

## Bir kez kontrol et

Telemetri istekleri (`frontend-logs`, `token-interactions/hover`) sahte 204 ile susturuluyor. F12 → Konsol'da
yeni bir hata ya da eksik token önizlemesi görürsen, uygulamada `--safe` ile, Edge'de eklentiyi kapatıp karşılaştır.

## Eski test kitinden kalanlar

- `seed-session.json` dosyan varsa (`%LOCALAPPDATA%\PadreTerminal\` ya da exe'nin yanı) **elle sil**:
  uygulama artık onu okumuyor ve silmiyor; içinde düz metin oturum verisi var.
- `%LOCALAPPDATA%\PadreTerminal\EBWebView-googletest`, `...\EBWebView-seed` ve `%LOCALAPPDATA%\PadreEdgeClean`
  klasörleri silinebilir.

WebView2 Runtime, Edge ve ekran kartı sürücüsü güncel kalsın; donanım hızlandırma açık olsun.
