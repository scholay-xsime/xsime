# 自建服务器指南

犀术IME 的账号、设备之间传文字、设置同步，默认用官方服务，其中传文字和同步需要会员。你也可以自己搭一台服务器，给自己或家里人用：**不经过官方服务，不需要会员，数据在你自己的机器上。**

English: [Self-hosting in brief](#self-hosting-in-brief)

## 先看这几条

- 需要带“服务器地址”设置的版本，也就是 1.2.3 之后的版本。
- 自建服务器上没有犀术AI。要用 AI，在犀术IME 里填自己的模型服务和密钥。
- 服务器要有 **https 地址**，所以要准备一个域名。Mac、iPhone 和 Android 上只能填 `https://` 的地址；只有 Windows 和 Linux 还能连自己局域网里的 `http://` 地址。
- 传的文字和同步的设置在设备上加密，服务器只保存和转交，读不到内容。服务器上能看到的是：账号邮箱、设备名称和系统、什么时候传过多少东西。

## 安装

需要：一台一直开着的 Linux 机器，装了 Docker；一个域名，解析到这台机器；对外开放 80 和 443 端口。

```bash
git clone https://github.com/scholay-xsime/xsime.git
```

```bash
cd xsime/server
```

```bash
cp .env.example .env
```

编辑 `.env`，把 `XSIME_DOMAIN` 改成你的域名。然后：

```bash
docker compose up -d --build
```

证书会自动申请。用浏览器打开 `https://你的域名/`，看到“这台服务器在运行”就好了。

在中国大陆构建镜像时如果下载不动，在 `.env` 里加一行，再执行上面那条命令：

```text
GOPROXY=https://goproxy.cn,direct
```

**只在家里局域网用**（不要域名；只有 Windows 和 Linux 的犀术IME 能连，Mac、iPhone 和 Android 不行）：

```bash
docker build -t xsime-server .
```

```bash
docker run -d --name xsime --restart unless-stopped -p 192.168.1.20:8080:8080 -v xsime-data:/data -e XSIME_ORIGIN=http://192.168.1.20:8080 xsime-server
```

两处 `192.168.1.20` 都换成这台机器在局域网里的地址。`-p` 前面写上这个地址，服务器就只在局域网这块网卡上接受连接。`XSIME_ORIGIN` 必须和你在 App 里填的地址一模一样。这种装法下面的命令里，`docker compose exec xsime` 都换成 `docker exec xsime`。

## 第一个账号

注册要注册码，免得陌生人来注册。注册码在第一次启动时生成，只在那一次的日志里显示一回。之后随时可以这样看：

```bash
docker compose exec xsime xsime-server code
```

注册码传出去了、不想让拿到的人再注册，就换一个。旧的立刻失效，已经注册的账号不受影响：

```bash
docker compose exec xsime xsime-server code --new
```

然后在任意一台设备上：

1. 打开犀术IME 的“设置 → 账号 → 服务器地址”，点“更改”，填 `https://你的域名`。
2. 点“登录或注册”。浏览器会打开你的服务器的登录页。
3. 点“还没有账号？注册”，填邮箱、密码和注册码。

邮箱在这里只是账号名，服务器不会发邮件，所以填一个你记得住的就行。家里其他人各自注册自己的账号，把注册码告诉他们。

都注册完以后，如果不想再有新账号，在 `.env` 里加一行 `XSIME_REGISTRATION=closed`，再执行一次 `docker compose up -d`。

## 连上其他设备

在每一台设备上都做一遍：把“服务器地址”改成同一个地址，用同一个账号登录。

登录以后，设备会出现在“我的设备”里。手机和电脑要配对一次：按“我的设备”页面上的提示，用手机扫电脑上的二维码。配对后就能互相传文字；打开“设置同步”，设置就会跟着走。

改服务器地址会退出当前账号，并清掉这台设备上原来的配对和同步状态。词库和本机设置不受影响。

## 备份

全部数据在一个文件里。服务器运行着也可以备份：

```bash
docker compose exec xsime xsime-server backup /data/backup.db
```

```bash
docker compose cp xsime:/data/backup.db ./xsime-backup-$(date +%Y%m%d).db
```

```bash
docker compose exec xsime rm /data/backup.db
```

第一条在数据卷里做出一份完整的副本，第二条把它拿到当前目录、文件名带上日期，第三条删掉数据卷里的那份。备份命令不会覆盖已有的文件，所以第三条不能省。把带日期的文件存到别处。

**恢复**（把文件名换成你要恢复的那一份）：

```bash
docker compose stop xsime
```

```bash
docker compose run --rm --no-deps --user root --entrypoint sh -v "$PWD/xsime-backup-20270101.db:/restore.db:ro" xsime -c 'rm -f /data/server.db-wal /data/server.db-shm && cp /restore.db /data/server.db && chown xsime /data/server.db'
```

```bash
docker compose start xsime
```

中间那条把备份放回数据卷，并删掉旧数据留下的两个临时文件（`server.db-wal`、`server.db-shm`）；不删的话，它们会被套用到恢复回来的数据上。恢复以后，备份之后才登录的设备要重新登录。

备份里的文字和设置是加密的，但账号邮箱、密码摘要和设备信息不是，请当作私人文件保管。

没有备份也不会丢输入法的数据：词库和设置都在各台设备上。服务器坏了，重装一台，各设备重新登录、重新配对一次就行。

## 更新

```bash
git pull
```

```bash
docker compose up -d --build
```

数据卷不会动。更新前先做一次备份。

## 常见问题

**忘了密码。** 服务器不发邮件，由搭服务器的人重设。下面的命令会显示一个新密码，登录后到 `https://你的域名/account/` 改成自己的：

```bash
docker compose exec xsime xsime-server password 邮箱
```

**有哪些账号。**

```bash
docker compose exec xsime xsime-server accounts
```

**注销账号。** 在 App 的账号页，或者在 `https://你的域名/account/`。账号、它的设备和服务器上为它保存的东西都会删除。

**换回官方服务。** 在“服务器地址”里把地址清空。官方服务的账号和自建服务器的账号互不相通。

**前面已经有自己的反向代理。** 不用 compose 里的 Caddy，只运行服务器这一个容器，而且只让它在本机接受连接：

```bash
docker build -t xsime-server .
```

```bash
docker run -d --name xsime --restart unless-stopped -p 127.0.0.1:8080:8080 -v xsime-data:/data -e XSIME_ORIGIN=https://你的域名 -e XSIME_TRUST_PROXY=on xsime-server
```

让你的反向代理把请求转到 `127.0.0.1:8080`，并给 `/api/account/events` 关掉响应缓冲、读超时设到 60 秒以上：它是一条一直开着的通知流。`-p` 前面的 `127.0.0.1` 不能省：`XSIME_TRUST_PROXY=on` 是让服务器相信代理报上来的来源地址，别人要是能绕过代理直接连到 8080 端口，就能冒充任何来源，登录次数的限制就不起作用了。代理和服务器不在同一台机器上时，把 `127.0.0.1` 换成只有代理能连到的那个内网地址，并用防火墙挡住其他来源。

**以前跑过这个目录里更早的服务器。** 1.2.3 之前 `server/` 里是一个没有任何 App 用过的草稿，数据文件叫 `xsime.db`。现在的服务器不读它，启动日志里会提醒一次。那时的账号需要重新注册；确认不需要后把 `xsime.db` 删掉就行。

**它保存多久。** 没被取走的文字最多保存 7 天，取走就删除。同步的设置一直保存，直到你在 App 里清空或注销账号。

更多细节（接口、配置、怎么测试）在 [server/README.md](../server/README.md)。

## Self-hosting in brief

XSIME can use a server of your own for accounts, sending text between your devices and keeping settings in step: no official service, no membership. It needs a version with the “Server address” setting (after 1.2.3). There is no 犀术AI on such a server; enter a model service of your own in the app for AI.

1. On a Linux machine with Docker and a domain name pointing at it: clone this repository, `cd server`, copy `.env.example` to `.env`, set `XSIME_DOMAIN`, then run `docker compose up -d --build`.
2. Read the registration code with `docker compose exec xsime xsime-server code` (it is printed once, at the first start; `code --new` replaces it).
3. On each device: Settings → Account → Server address → `https://your-domain`, then sign in. Register the first time, with the code. Pair phone and computer once under “My devices”.
4. Back up with `docker compose exec xsime xsime-server backup /data/backup.db`, copy the file out and delete it from the volume (a backup never overwrites a file). Update with `git pull` and `docker compose up -d --build`.

The address must be `https://`. XSIME on Windows and Linux also takes plain `http://` for private network addresses; on Mac, iPhone and Android it does not.
