# Proxies

SSH, SFTP and FTP sessions can reach their server through a SOCKS5 or an HTTP CONNECT proxy.

- [Settings](#settings)
- [Environment variables](#environment-variables)
- [User name and password](#user-name-and-password)
- [Proxy Jump and Proxy Command](#proxy-jump-and-proxy-command)
- [What a proxy has to allow](#what-a-proxy-has-to-allow)
- [When a connect fails](#when-a-connect-fails)

## Settings

The Proxy Options are a group in the Inheritable Settings. Every server uses the group `default` until it picks another
one, and can override single settings. The setting Proxy decides where the proxy comes from:

| Proxy | Effect |
|---|---|
| No proxy | The default. Connects directly, also when environment variables name a proxy. |
| From environment variables | Uses the proxy named by the [environment variables](#environment-variables), connects directly without one. |
| SOCKS5 | Uses the SOCKS5 proxy given in the settings. |
| HTTP CONNECT | Uses the HTTP proxy given in the settings. It has to support the CONNECT method. |

- **Proxy Port**: 1080 when it is not set, for both kinds. Many HTTP proxies listen on another one, Squid on 3128 for
  example.
- **Resolve Server Names Through the Proxy** (SOCKS5): the proxy looks up the server's address. Switched off, your
  computer does. An HTTP CONNECT proxy always looks it up itself.
- **Hosts Without Proxy** (SOCKS5 and HTTP CONNECT): servers that are connected to directly. An entry is
  - a name, which also covers its subdomains: `example.com` covers `ftp.example.com`,
  - an IP address or a range like `10.0.0.0/8`, for servers that are given by address,
  - `*` alone for every server. Forms like `*.example.com` or `example.com:21` match nothing.

  For SSH, the `HostName` of your SSH configuration file is compared, not the alias.

An FTP session opens a new connection for each listing and each transfer. All of them go through the proxy.

## Environment variables

They only count where Proxy is set to From environment variables. Set it in the group `default` to use them for every
server that keeps this group.

| Session | Variables, the first one that is set counts |
|---|---|
| FTP | `ftp_proxy`, `FTP_PROXY`, `all_proxy`, `ALL_PROXY` |
| SSH, SFTP | `all_proxy`, `ALL_PROXY` |

`no_proxy` and `NO_PROXY` list the servers to connect to directly, separated by commas, with the same entries as Hosts
Without Proxy. `http_proxy` and `https_proxy` are not used, they are meant for web traffic.

A value looks like `scheme://user:password@host:port`. User, password and port are optional. Special characters in the
user name and the password are percent-encoded, `%` as `%25`, `/` as `%2F` and `@` as `%40`. A user name cannot contain
a `:`.

| Scheme | Proxy |
|---|---|
| `socks5h` | SOCKS5, the proxy looks up server names |
| `socks5`, `socks` | SOCKS5, your computer looks up server names |
| `http`, or no scheme | HTTP CONNECT |

Any other scheme makes the connect fail with a message that names the variable.

With From environment variables selected, the settings show which proxy the variables give. Variables set in a shell
profile only reach applications started from that shell, so not one started from the desktop menu or the Finder.

## User name and password

The user name is a setting. The password is asked for at the first connect that needs it, kept until the application
ends and never stored. A password in an environment variable is used without asking. The proxy receives both
unencrypted, so do not use one that also protects something else.

What passes through the proxy is as protected as without one: SSH, SFTP and FTP over TLS stay encrypted, plain FTP is
readable for the proxy.

## Proxy Jump and Proxy Command

Proxy Jump and Proxy Command can be set in the SSH options or in your SSH configuration file. Together with a proxy:

| Proxy | Linux, macOS | Windows |
|---|---|---|
| No proxy | Proxy Jump or Proxy Command is used | A Proxy Jump is ignored, the session connects directly. A Proxy Command makes the connect fail. |
| From environment variables | Proxy Jump or Proxy Command is used, the proxy is not | A Proxy Jump is ignored and the proxy is used. A Proxy Command makes the connect fail. |
| SOCKS5, HTTP CONNECT | The connect is refused, unless the server is one of the Hosts Without Proxy | A Proxy Jump is ignored and the proxy is used. A Proxy Command makes the connect fail. |

If your SSH configuration file uses `Match exec` or `Match localnetwork`, the app may not be able to tell whether a
Proxy Jump or Proxy Command applies. With SOCKS5 and HTTP CONNECT the connect is refused then as well. Ignore SSH
Configuration File in the SSH options of the session leaves the file out.

On Windows neither of the two is available. A Proxy Command that a session inherits is turned off with `none` in the
session.

## What a proxy has to allow

SSH and SFTP need tunnels to the server's port, usually 22. FTP needs more:

- **Ports**: 21, or 990 for implicit TLS, and the passive port range of the FTP server. HTTP proxies often allow tunnels
  to port 443 only.
- **One outgoing address**: FTP servers refuse a transfer that comes from another address than the login.
- **Idle time**: the connection of the login is silent during a transfer. A proxy that closes silent connections has to
  wait longer than the longest transfer takes. Otherwise an upload fails at its end, although all of it was sent, and
  the file does not appear under its name.
- **Number of connections**: a session holds several connections, and all users of a proxy count as one address for the
  limits of the server.

For a server with the passive ports 30000 to 30999:

**Squid** (`squid.conf`): the stock rules allow tunnels to the ports in `SSL_ports` only, and none outside of
`Safe_ports`. Add the ports to both lists:

```
acl SSL_ports port 21 22 990 30000-30999
acl Safe_ports port 21 22 990 30000-30999
```

`read_timeout` closes a silent connection, after 15 minutes by default.

The stock rules also let only the proxy's own machine in. `http_access allow localnet` admits the local network.

**Dante** (`sockd.conf`) allows every port unless a rule names some. It uses one outgoing address as long as
`external.rotation` is not set.

**tinyproxy** (`tinyproxy.conf`) allows every port as long as there is no `ConnectPort` line. `ConnectPort` takes single
ports, no ranges. `Timeout` is the idle time in seconds, 600 by default.

If the name of an FTP server stands for several addresses, the proxy may lead a transfer to another server than the
login. Switch Resolve Server Names Through the Proxy off if transfers fail for that reason, or enter an address.

## When a connect fails

| Message | Reason |
|---|---|
| "Could not connect to the proxy: ...", for FTP "Could not connect: ..." | The proxy does not run, or its host or port is wrong. |
| "The proxy requires a user name" | Set the Proxy User Name. |
| "The proxy refused the user name or password" | The password is asked for again at the next connect. One from an environment variable has to be corrected there. |
| "The proxy answered ..." with the status 403, or "The SOCKS5 proxy answered that its rules do not allow the connection" | The proxy does not allow tunnels to this server or port. |
| "The proxy answered ..." with the status 500 or 503, or "The SOCKS5 proxy answered that the host is unreachable" | The proxy cannot reach the server or does not know its name. |
| "The proxy did not answer in time" | The proxy waits for a server that does not answer, or has too many connections. With SOCKS5, the port may belong to an HTTP proxy. |
| "The proxy closed the connection during the handshake" | With HTTP CONNECT, the port may belong to a SOCKS5 proxy. |
| "The proxy does not speak SOCKS5" | The port belongs to another kind of server. |

A proxy often takes an upload faster than it can pass it on. After the last byte, an FTP session waits up to 5 minutes
for the server to receive the rest, or for the Transfer Stall Timeout of the FTP options if that is longer. Then the
upload fails with "The server did not end the upload's data connection in time", over TLS with "The server did not end
the upload's TLS in time". A longer Transfer Stall Timeout helps if the rest needs more time.

A file whose upload is cut off can look complete to an FTP server behind a proxy, as proxies end the connection
normally.
