// Wait window for Solid Edge startup:
//   osascript -l JavaScript wait-window.js <pid> <title> <status-file> <log-file> [<choice-file>]
// Displays launcher progress steps and the tail of start.log. As soon as process <pid> (after exec:
// Edge.exe) opens its splash screen, brings Solid Edge to the front and sits behind it; closes when
// the main window appears, the process exits, the user closes it, or after 15 minutes.
// With <choice-file> (first launch), prompts once for "Installed"/"Portable" and writes installed,
// portable, or cancel to that file.
ObjC.import('Cocoa');
ObjC.import('CoreGraphics');

const SA = Application.currentApplication();
SA.includeStandardAdditions = true;

const W = 560, H = 360;

function run(argv) {
  const pid = parseInt(argv[0], 10);
  const title = argv[1] || 'Starting Solid Edge …';
  const statusFile = argv[2] || '';
  const logFile = argv[3] || '';
  const choiceFile = argv[4] || '';

  const app = $.NSApplication.sharedApplication;
  app.setActivationPolicy($.NSApplicationActivationPolicyAccessory);

  const ui = buildWindow(title);
  if (choiceFile) {
    ui.steps.stringValue = readTail(statusFile, 1) + '\n⏳  Waiting for your choice: Installed or Portable';
    showFront(ui.win);
    let answer = 'cancel';
    let userName = '';
    let userOrg = '';
    try {
      SA.activate();
      const r = SA.displayDialog(CHOICE_TEXT, {
        withTitle: 'Solid Edge 2026 – Setup',
        buttons: ['Cancel', 'Portable', 'Installed'],
        cancelButton: 'Cancel', withIcon: 'note'
      });
      answer = r.buttonReturned === 'Portable' ? 'portable' : 'installed';
    } catch (e) { answer = 'cancel'; }
    if (answer !== 'cancel') {
      ui.steps.stringValue = readTail(statusFile, 1) + '\n⏳  Waiting for your user profile (Full Name & Organization)';
      let defaultName = '';
      try { defaultName = (ObjC.unwrap($.NSFullUserName()) || '').replace(/[\r\n]+/g, ' ').trim(); } catch (e) {}
      try {
        SA.activate();
        const rn = SA.displayDialog('Enter your full name for Solid Edge document properties (Author / Owner):', {
          withTitle: 'Solid Edge 2026 – User Profile',
          defaultAnswer: defaultName,
          buttons: ['Skip', 'Continue'],
          defaultButton: 'Continue',
          withIcon: 'note'
        });
        if (rn.buttonReturned === 'Continue') userName = (rn.textReturned || '').replace(/[\r\n]+/g, ' ').trim();
      } catch (e) { userName = ''; }
      try {
        SA.activate();
        const ro = SA.displayDialog('Enter your organization or university (optional, e.g. KU Leuven):', {
          withTitle: 'Solid Edge 2026 – Organization',
          defaultAnswer: '',
          buttons: ['Skip', 'Continue'],
          defaultButton: 'Continue',
          withIcon: 'note'
        });
        if (ro.buttonReturned === 'Continue') userOrg = (ro.textReturned || '').replace(/[\r\n]+/g, ' ').trim();
      } catch (e) { userOrg = ''; }
    }
    const payload = answer + '\n' + userName + '\n' + userOrg + '\n';
    $(payload).writeToFileAtomicallyEncodingError(choiceFile, true, $.NSUTF8StringEncoding, null);
    if (answer === 'cancel') { ui.win.close; cleanup(statusFile, logFile, choiceFile); return; }
    showFront(ui.win);
  } else {
    showFront(ui.win);
  }

  const start = Date.now();
  const deadline = start + 15 * 60 * 1000;
  let lastOutput = '';
  let splashWindow = 0;
  while (Date.now() < deadline) {
    pumpEvents(app, 0.5);
    const s = Math.round((Date.now() - start) / 1000);
    ui.elapsed.stringValue = 'running for ' + (s >= 60 ? Math.floor(s / 60) + ' min ' : '') + (s % 60) + ' s';
    ui.steps.stringValue = readTail(statusFile, 1);
    const output = readTail(logFile, 12);
    if (output !== lastOutput) {
      ui.tv.string = output;
      ui.tv.scrollToEndOfDocument(null);
      lastOutput = output;
    }
    if (!processAlive(pid)) break;
    if (!ui.win.isVisible && !ui.win.isMiniaturized) break;
    const windows = largeWindows(pid);
    const numbers = windows.map(w => w.num);
    if (!splashWindow && windows.length) {
      splashWindow = windows[0].num;
      const r = windows[0].bounds, screenH = $.NSScreen.screens.objectAtIndex(0).frame.size.height;
      const fh = ui.win.frame.size.height, fw = ui.win.frame.size.width;
      if (r.Width >= fw && r.Height >= fh)
        ui.win.setFrameOrigin($.NSMakePoint(r.X + (r.Width - fw) / 2, screenH - (r.Y + (r.Height - fh) / 2) - fh));
      bringToFront(pid);
      ui.win.orderWindowRelativeTo($.NSWindowBelow, splashWindow);
    } else if (splashWindow && (numbers.some(n => n !== splashWindow) || numbers.indexOf(splashWindow) < 0)) {
      break;
    }
  }
  ui.win.close;
  if (choiceFile) cleanup(statusFile, logFile, choiceFile);
}

function buildWindow(title) {
  const win = $.NSWindow.alloc.initWithContentRectStyleMaskBackingDefer($.NSMakeRect(0, 0, W, H),
    $.NSWindowStyleMaskTitled | $.NSWindowStyleMaskClosable | $.NSWindowStyleMaskMiniaturizable,
    $.NSBackingStoreBuffered, false);
  win.title = 'Solid Edge 2026';
  win.releasedWhenClosed = false;
  win.center;
  const v = $.NSView.alloc.initWithFrame($.NSMakeRect(0, 0, W, H));
  win.contentView.addSubview(v);

  const spinner = $.NSProgressIndicator.alloc.initWithFrame($.NSMakeRect(20, H - 52, 28, 28));
  spinner.style = $.NSProgressIndicatorStyleSpinning;
  spinner.startAnimation(null);
  v.addSubview(spinner);

  const header = $.NSTextField.labelWithString(title);
  header.frame = $.NSMakeRect(60, H - 48, W - 80, 22);
  header.font = $.NSFont.boldSystemFontOfSize(15);
  v.addSubview(header);

  const elapsed = $.NSTextField.labelWithString('');
  elapsed.frame = $.NSMakeRect(60, H - 68, W - 80, 18);
  elapsed.font = $.NSFont.systemFontOfSize(11);
  elapsed.textColor = $.NSColor.secondaryLabelColor;
  v.addSubview(elapsed);

  const steps = $.NSTextField.wrappingLabelWithString('');
  steps.frame = $.NSMakeRect(24, 168, W - 48, 104);
  steps.font = $.NSFont.systemFontOfSize(12.5);
  v.addSubview(steps);

  const scroll = $.NSScrollView.alloc.initWithFrame($.NSMakeRect(20, 20, W - 40, 138));
  scroll.hasVerticalScroller = true;
  scroll.borderType = $.NSBezelBorder;
  const tv = $.NSTextView.alloc.initWithFrame($.NSMakeRect(0, 0, W - 44, 138));
  tv.editable = false;
  tv.font = $.NSFont.monospacedSystemFontOfSizeWeight(10, 0);
  tv.textColor = $.NSColor.colorWithCalibratedWhiteAlpha(0.85, 1);
  tv.backgroundColor = $.NSColor.colorWithCalibratedWhiteAlpha(0.12, 1);
  scroll.documentView = tv;
  v.addSubview(scroll);

  return { win: win, progress: v, elapsed: elapsed, steps: steps, tv: tv };
}

const CHOICE_TEXT =
  'How would you like to set up Solid Edge?\n\n' +
  'INSTALLED\nMetalSharp Wine 17.0 is placed inside the app, and the Windows prefix with your Solid Edge settings goes into ' +
  '~/Library/Application Support/SolidEdge2026. Updating the app preserves your settings. ' +
  'An uninstaller ("Uninstall Solid Edge") is placed next to the app.\n\n' +
  'PORTABLE\nEverything lives inside the app, leaving nothing outside – deleting the app removes everything. ' +
  'Updating the app resets Solid Edge settings. Your drawings in Mac folders are kept. ' +
  'After copying to another Mac, the first launch takes longer while macOS verifies the full bundle (~22 GB).';

function pumpEvents(app, seconds) {
  const until = $.NSDate.dateWithTimeIntervalSinceNow(seconds);
  for (;;) {
    const ev = app.nextEventMatchingMaskUntilDateInModeDequeue($.NSEventMaskAny, until, $.NSDefaultRunLoopMode, true);
    if (!ev || ev.isNil()) break;
    app.sendEvent(ev);
  }
}

function cleanup(status, log, choice) {
  try {
    SA.doShellScript('rm -f ' + [status, log, choice].map(quoted).join(' ') + '; rmdir ' + quoted(choice.replace(/\/[^/]*$/, '')));
  } catch (e) {}
}

function readTail(path, n) {
  if (!path) return '';
  try {
    const cmd = n === 1 ? 'cat ' : 'tail -c 20000 ';
    const t = SA.doShellScript(cmd + quoted(path) + " | tr -d '\\r' | grep -v '^[[:space:]]*$'" + (n === 1 ? '' : ' | tail -n ' + n));
    return t.replace(/\x1b\[[0-9;]*m/g, '');
  } catch (e) { return ''; }
}
function quoted(p) { return "'" + p.replace(/'/g, "'\\''") + "'"; }

function processAlive(pid) {
  try { SA.doShellScript('kill -0 ' + pid); return true; } catch (e) { return false; }
}

function bringToFront(pid) {
  try {
    const app = $.NSRunningApplication.runningApplicationWithProcessIdentifier(pid);
    if (app && !app.isNil()) app.activateWithOptions($.NSApplicationActivateAllWindows);
  } catch (e) {}
}

function showFront(win) {
  try { SA.activate(); } catch (e) {}
  win.makeKeyAndOrderFront(null);
}

function largeWindows(pid) {
  const ref = $.CGWindowListCopyWindowInfo($.kCGWindowListOptionOnScreenOnly | $.kCGWindowListExcludeDesktopElements, $.kCGNullWindowID);
  const list = ObjC.deepUnwrap(ObjC.castRefToObject(ref)) || [];
  const out = [];
  for (const w of list) {
    if (w.kCGWindowOwnerPID !== pid || w.kCGWindowLayer !== 0) continue;
    const b = w.kCGWindowBounds || {};
    if ((b.Width || 0) >= 300 && (b.Height || 0) >= 150) out.push({ num: w.kCGWindowNumber, bounds: b });
  }
  return out;
}
