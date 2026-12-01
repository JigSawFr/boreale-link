# Changelog

## 0.2.0 (2026-12-01)

### Features

* **agent:** check the clock once a day by default ([#42](https://github.com/JigSawFr/boreale-link/pull/42))

## 0.1.0 (2026-11-30)

First release.

### Features

* **sync:** expose the weekly play budget to Home Assistant ([#40](https://github.com/JigSawFr/boreale-link/pull/40))
* **rules:** apply the weekly play budget in the agent ([#37](https://github.com/JigSawFr/boreale-link/pull/37))
* **sync:** expose the eye-care pauses to Home Assistant ([#38](https://github.com/JigSawFr/boreale-link/pull/38))
* **agent:** arm the eye-care pauses from rules.json breaks ([#36](https://github.com/JigSawFr/boreale-link/pull/36))
* **agent:** apply the play timer's local rules without the remote link ([#34](https://github.com/JigSawFr/boreale-link/pull/34))
* **agent:** publish the icon of any app in the foreground ([#28](https://github.com/JigSawFr/boreale-link/pull/28))
* **agent:** check the newest versions and the clocks ([#25](https://github.com/JigSawFr/boreale-link/pull/25))
* **agent:** this repository builds the agent and a release carries it ([#24](https://github.com/JigSawFr/boreale-link/pull/24))
* **relay:** the agent's control commands: info, leave the broker, come back ([#22](https://github.com/JigSawFr/boreale-link/pull/22))
* **agent:** the shared agent sysmodule and PlayGuard's module of it live here ([#21](https://github.com/JigSawFr/boreale-link/pull/21))
* **app:** a publish key in the registry file, which unlocks the homebrew's module in the agent ([#20](https://github.com/JigSawFr/boreale-link/pull/20))
* **relay:** the client of the agent's bl:link service, the wire structures and the buffers' codec ([#19](https://github.com/JigSawFr/boreale-link/pull/19))
* **relay:** the rules of the bl:link relay, which topics a module may publish and its queue of orders ([#18](https://github.com/JigSawFr/boreale-link/pull/18))
* **updates:** the newest release of each homebrew, checked once for all ([#10](https://github.com/JigSawFr/boreale-link/pull/10))
* **prefs:** the look the homebrews share ([#9](https://github.com/JigSawFr/boreale-link/pull/9))
* **cache:** the games' icons and names shared by the homebrews ([#8](https://github.com/JigSawFr/boreale-link/pull/8))
* **notices:** the shared bell's files, config/boreale/notices/, and a JSON reader ([#7](https://github.com/JigSawFr/boreale-link/pull/7))
* **app:** the registry of the Boréale homebrews installed, config/boreale/apps/ ([#6](https://github.com/JigSawFr/boreale-link/pull/6))
* **link-conf:** config/boreale/link.conf, the broker's settings every homebrew shares ([#5](https://github.com/JigSawFr/boreale-link/pull/5))
* **kv:** read the schema of a file and write back the keys a version does not know ([#3](https://github.com/JigSawFr/boreale-link/pull/3))
* **link:** the transport, the broker session and the flat files' reader, from PlayGuard ([#1](https://github.com/JigSawFr/boreale-link/pull/1))

### Bug Fixes

* **sync:** let the week date format show its width to the compiler ([#39](https://github.com/JigSawFr/boreale-link/pull/39))
* **sync:** publish the state again after the module was switched off ([#35](https://github.com/JigSawFr/boreale-link/pull/35))
* **agent:** read the console off the loop and time each service ([#29](https://github.com/JigSawFr/boreale-link/pull/29))

### Performance Improvements

* **sync:** do not republish an unchanged state or system document ([#30](https://github.com/JigSawFr/boreale-link/pull/30))

### Code Refactoring

* **sync:** stop reading the broker's keys from sync.conf ([#26](https://github.com/JigSawFr/boreale-link/pull/26))
* **agent:** the agent is boreale-link, and bl:link's Shutdown is its only stop ([#23](https://github.com/JigSawFr/boreale-link/pull/23))
