# Instructions

- Following Playwright test failed.
- Explain why, be concise, respect Playwright best practices.
- Provide a snippet of code with the fix, if possible.

# Test info

- Name: full-app.spec.ts >> E2E full app — real Chromium, frontend/index.html, Yjs, WebSocket→Paxos >> Collaboration: concurrent edits from two tabs eventually match (eventual consistency)
- Location: full-app.spec.ts:76:3

# Error details

```
TimeoutError: browserType.launch: Timeout 180000ms exceeded.
Call log:
  - <launching> /var/folders/0k/qry4dty147g691t1zt2znfv80000gn/T/cursor-sandbox-cache/a75fc3bc7ab368f86276161095ad7f01/playwright/chromium_headless_shell-1217/chrome-headless-shell-mac-x64/chrome-headless-shell --disable-field-trial-config --disable-background-networking --disable-background-timer-throttling --disable-backgrounding-occluded-windows --disable-back-forward-cache --disable-breakpad --disable-client-side-phishing-detection --disable-component-extensions-with-background-pages --disable-component-update --no-default-browser-check --disable-default-apps --disable-dev-shm-usage --disable-extensions --disable-features=AvoidUnnecessaryBeforeUnloadCheckSync,BoundaryEventDispatchTracksNodeRemoval,DestroyProfileOnBrowserClose,DialMediaRouteProvider,GlobalMediaControls,HttpsUpgrades,LensOverlay,MediaRouter,PaintHolding,ThirdPartyStoragePartitioning,Translate,AutoDeElevate,RenderDocument,OptimizationHints --enable-features=CDPScreenshotNewSurface --allow-pre-commit-input --disable-hang-monitor --disable-ipc-flooding-protection --disable-popup-blocking --disable-prompt-on-repost --disable-renderer-backgrounding --force-color-profile=srgb --metrics-recording-only --no-first-run --password-store=basic --use-mock-keychain --no-service-autorun --export-tagged-pdf --disable-search-engine-choice-screen --unsafely-disable-devtools-self-xss-warnings --edge-skip-compat-layer-relaunch --enable-automation --disable-infobars --disable-search-engine-choice-screen --disable-sync --enable-unsafe-swiftshader --headless --hide-scrollbars --mute-audio --blink-settings=primaryHoverType=2,availableHoverTypes=2,primaryPointerType=4,availablePointerTypes=4 --no-sandbox --user-data-dir=/var/folders/0k/qry4dty147g691t1zt2znfv80000gn/T/playwright_chromiumdev_profile-GYW5D6 --remote-debugging-pipe --no-startup-window
  - <launched> pid=41141
  - [pid=41141][err] Received signal 11 SEGV_MAPERR 000000000010
  - [pid=41141][err]  [0x0001087432c3]
  - [pid=41141][err]  [0x000108747103]
  - [pid=41141][err]  [0x7ff817dfefdd]
  - [pid=41141][err]  [0x000000000000]
  - [pid=41141][err]  [0x0001053f5065]
  - [pid=41141][err]  [0x000104db8061]
  - [pid=41141][err]  [0x000104fce176]
  - [pid=41141][err]  [0x0001067669b2]
  - [pid=41141][err]  [0x0001067679dc]
  - [pid=41141][err]  [0x00020d59b366]
  - [pid=41141][err] [end of stack trace]

```