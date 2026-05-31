# Instructions

- Following Playwright test failed.
- Explain why, be concise, respect Playwright best practices.
- Provide a snippet of code with the fix, if possible.

# Test info

- Name: full-app.spec.ts >> E2E full app — real Chromium, frontend/index.html, Yjs, WebSocket→Paxos >> Collaboration: concurrent edits from two tabs eventually match (eventual consistency)
- Location: full-app.spec.ts:76:3

# Error details

```
Error: browserType.launch: Target page, context or browser has been closed
Browser logs:

<launching> /var/folders/0k/qry4dty147g691t1zt2znfv80000gn/T/cursor-sandbox-cache/a75fc3bc7ab368f86276161095ad7f01/playwright/chromium_headless_shell-1217/chrome-headless-shell-mac-x64/chrome-headless-shell --disable-field-trial-config --disable-background-networking --disable-background-timer-throttling --disable-backgrounding-occluded-windows --disable-back-forward-cache --disable-breakpad --disable-client-side-phishing-detection --disable-component-extensions-with-background-pages --disable-component-update --no-default-browser-check --disable-default-apps --disable-dev-shm-usage --disable-extensions --disable-features=AvoidUnnecessaryBeforeUnloadCheckSync,BoundaryEventDispatchTracksNodeRemoval,DestroyProfileOnBrowserClose,DialMediaRouteProvider,GlobalMediaControls,HttpsUpgrades,LensOverlay,MediaRouter,PaintHolding,ThirdPartyStoragePartitioning,Translate,AutoDeElevate,RenderDocument,OptimizationHints --enable-features=CDPScreenshotNewSurface --allow-pre-commit-input --disable-hang-monitor --disable-ipc-flooding-protection --disable-popup-blocking --disable-prompt-on-repost --disable-renderer-backgrounding --force-color-profile=srgb --metrics-recording-only --no-first-run --password-store=basic --use-mock-keychain --no-service-autorun --export-tagged-pdf --disable-search-engine-choice-screen --unsafely-disable-devtools-self-xss-warnings --edge-skip-compat-layer-relaunch --enable-automation --disable-infobars --disable-search-engine-choice-screen --disable-sync --enable-unsafe-swiftshader --headless --hide-scrollbars --mute-audio --blink-settings=primaryHoverType=2,availableHoverTypes=2,primaryPointerType=4,availablePointerTypes=4 --no-sandbox --user-data-dir=/var/folders/0k/qry4dty147g691t1zt2znfv80000gn/T/playwright_chromiumdev_profile-FGOm4k --remote-debugging-pipe --no-startup-window
<launched> pid=36716
[pid=36716][err] Received signal 11 SEGV_MAPERR 000000000010
[pid=36716][err]  [0x00010a9172c3]
[pid=36716][err]  [0x00010a91b103]
[pid=36716][err]  [0x7ff817dfefdd]
[pid=36716][err]  [0x000000000000]
[pid=36716][err]  [0x0001075c9065]
[pid=36716][err]  [0x000106f8c061]
[pid=36716][err]  [0x0001071a2176]
[pid=36716][err]  [0x00010893a9b2]
[pid=36716][err]  [0x00010893b9dc]
[pid=36716][err]  [0x00020f6f1366]
[pid=36716][err] [end of stack trace]
Call log:
  - <launching> /var/folders/0k/qry4dty147g691t1zt2znfv80000gn/T/cursor-sandbox-cache/a75fc3bc7ab368f86276161095ad7f01/playwright/chromium_headless_shell-1217/chrome-headless-shell-mac-x64/chrome-headless-shell --disable-field-trial-config --disable-background-networking --disable-background-timer-throttling --disable-backgrounding-occluded-windows --disable-back-forward-cache --disable-breakpad --disable-client-side-phishing-detection --disable-component-extensions-with-background-pages --disable-component-update --no-default-browser-check --disable-default-apps --disable-dev-shm-usage --disable-extensions --disable-features=AvoidUnnecessaryBeforeUnloadCheckSync,BoundaryEventDispatchTracksNodeRemoval,DestroyProfileOnBrowserClose,DialMediaRouteProvider,GlobalMediaControls,HttpsUpgrades,LensOverlay,MediaRouter,PaintHolding,ThirdPartyStoragePartitioning,Translate,AutoDeElevate,RenderDocument,OptimizationHints --enable-features=CDPScreenshotNewSurface --allow-pre-commit-input --disable-hang-monitor --disable-ipc-flooding-protection --disable-popup-blocking --disable-prompt-on-repost --disable-renderer-backgrounding --force-color-profile=srgb --metrics-recording-only --no-first-run --password-store=basic --use-mock-keychain --no-service-autorun --export-tagged-pdf --disable-search-engine-choice-screen --unsafely-disable-devtools-self-xss-warnings --edge-skip-compat-layer-relaunch --enable-automation --disable-infobars --disable-search-engine-choice-screen --disable-sync --enable-unsafe-swiftshader --headless --hide-scrollbars --mute-audio --blink-settings=primaryHoverType=2,availableHoverTypes=2,primaryPointerType=4,availablePointerTypes=4 --no-sandbox --user-data-dir=/var/folders/0k/qry4dty147g691t1zt2znfv80000gn/T/playwright_chromiumdev_profile-FGOm4k --remote-debugging-pipe --no-startup-window
  - <launched> pid=36716
  - [pid=36716][err] Received signal 11 SEGV_MAPERR 000000000010
  - [pid=36716][err]  [0x00010a9172c3]
  - [pid=36716][err]  [0x00010a91b103]
  - [pid=36716][err]  [0x7ff817dfefdd]
  - [pid=36716][err]  [0x000000000000]
  - [pid=36716][err]  [0x0001075c9065]
  - [pid=36716][err]  [0x000106f8c061]
  - [pid=36716][err]  [0x0001071a2176]
  - [pid=36716][err]  [0x00010893a9b2]
  - [pid=36716][err]  [0x00010893b9dc]
  - [pid=36716][err]  [0x00020f6f1366]
  - [pid=36716][err] [end of stack trace]
  - [pid=36716] <gracefully close start>
  - [pid=36716] <kill>
  - [pid=36716] <will force kill>
  - [pid=36716] exception while trying to kill process: Error: kill EPERM
  - [pid=36716] <process did exit: exitCode=null, signal=SIGSEGV>
  - [pid=36716] starting temporary directories cleanup
  - [pid=36716] finished temporary directories cleanup
  - [pid=36716] <gracefully close end>

```