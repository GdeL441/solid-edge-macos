// Wait window for Solid Edge startup:
//   osascript -l JavaScript warten.js <pid> <title> <status-file> <log-file> [<choice-file>]
// Displays the launcher's steps (lines from the status file) and the last lines of the live output
// (start.log) so the user can see progress. As soon as process <pid> (after the launcher's exec:
// Edge.exe) shows its splash screen, it brings Solid Edge to the front and places itself behind it; it closes when
// the main window appears, the process exits, the user closes it, or after 15 minutes.
// With <choice-file> (first launch, mode not yet chosen), the window first prompts via dialog "Installed"/"Portable"
// and writes the answer (installiert, portabel, or abbrechen) to that file; the launcher waits for it. The files
// are then in a temporary folder, which the window cleans up at the end.
ObjC.import('Cocoa');
ObjC.import('CoreGraphics');

const SA = Application.currentApplication();
SA.includeStandardAdditions = true;

const B = 560, H = 360;


function run(argv) {
  const pid = parseInt(argv[0], 10);
  const titel = argv[1] || 'Starting Solid Edge …';
  const statusDatei = argv[2] || '';
  const logDatei = argv[3] || '';
  const wahlDatei = argv[4] || '';

  const app = $.NSApplication.sharedApplication;
  app.setActivationPolicy($.NSApplicationActivationPolicyAccessory);   // no separate Dock icon

  const f = fensterBauen(titel);
  if (wahlDatei) {
    // Choice as a standard macOS dialog (StandardAdditions): reliably clickable. No default button – neither
    // option is highlighted; Esc = Cancel.
    // The wait window stays behind it and shows "Waiting for your choice" in the meantime.
    f.schritte.stringValue = lesen(statusDatei, 1) + '\n⏳  Waiting for your choice: Installed or Portable';
    vornZeigen(f.win);
    let antwort = 'abbrechen';
    try {
      SA.activate();
      const r = SA.displayDialog(WAHL_TEXT, {
        withTitle: 'Solid Edge 2026 – Setup',
        buttons: ['Cancel', 'Portable', 'Installed'],
        cancelButton: 'Cancel', withIcon: 'note'
      });
      antwort = r.buttonReturned === 'Portable' ? 'portabel' : 'installiert';
    } catch (e) { antwort = 'abbrechen'; }   // Cancel/Esc throws an error
    $(antwort).writeToFileAtomicallyEncodingError(wahlDatei, true, $.NSUTF8StringEncoding, null);
    if (antwort === 'abbrechen') { f.win.close; aufraeumen(statusDatei, logDatei, wahlDatei); return; }
    vornZeigen(f.win);
  } else {
    vornZeigen(f.win);
  }

  const start = Date.now();
  const ende = start + 15 * 60 * 1000;
  let letzteAusgabe = '';
  let startbild = 0;   // window number of Solid Edge's splash screen
  while (Date.now() < ende) {
    ereignisse(app, 0.5);
    const s = Math.round((Date.now() - start) / 1000);
    f.zeit.stringValue = 'running for ' + (s >= 60 ? Math.floor(s / 60) + ' min ' : '') + (s % 60) + ' s';
    f.schritte.stringValue = lesen(statusDatei, 1);
    const ausgabe = lesen(logDatei, 12);
    if (ausgabe !== letzteAusgabe) {
      f.tv.string = ausgabe;
      f.tv.scrollToEndOfDocument(null);
      letzteAusgabe = ausgabe;
    }
    if (!prozessLebt(pid)) break;
    if (!f.win.isVisible && !f.win.isMiniaturized) break;   // closed by user
    // First large window = splash screen. Wine initially shows it empty (invisible) for a few seconds and does not
    // bring Solid Edge to the front itself. The wait window (while it is the active app) therefore hands focus
    // to Solid Edge and places itself centered directly behind the splash screen: while the splash is empty, the wait
    // window remains visible; once rendered, the splash covers it. Close when the main window appears or splash closes.
    const fenster = grosseFenster(pid);
    const nummern = fenster.map(w => w.nummer);
    if (!startbild && fenster.length) {
      startbild = fenster[0].nummer;
      const r = fenster[0].rahmen, hoehe = $.NSScreen.screens.objectAtIndex(0).frame.size.height;
      const fh = f.win.frame.size.height, fb = f.win.frame.size.width;
      if (r.Width >= fb && r.Height >= fh)
        f.win.setFrameOrigin($.NSMakePoint(r.X + (r.Width - fb) / 2, hoehe - (r.Y + (r.Height - fh) / 2) - fh));
      nachVorn(pid);
      f.win.orderWindowRelativeTo($.NSWindowBelow, startbild);
    } else if (startbild && (nummern.some(n => n !== startbild) || nummern.indexOf(startbild) < 0)) {
      break;   // do not bring Solid Edge to the front again – avoid interrupting users working elsewhere
    }
  }
  f.win.close;
  if (wahlDatei) aufraeumen(statusDatei, logDatei, wahlDatei);
}

// Window with header, steps, and live output.
function fensterBauen(titel) {
  // Normal window with close/minimize buttons (not "always on top") – can be dismissed at any time.
  const win = $.NSWindow.alloc.initWithContentRectStyleMaskBackingDefer($.NSMakeRect(0, 0, B, H),
    $.NSWindowStyleMaskTitled | $.NSWindowStyleMaskClosable | $.NSWindowStyleMaskMiniaturizable,
    $.NSBackingStoreBuffered, false);
  win.title = 'Solid Edge 2026';
  win.releasedWhenClosed = false;
  win.center;
  // Progress in its own view so the choice dialog can cover it beforehand.
  const v = $.NSView.alloc.initWithFrame($.NSMakeRect(0, 0, B, H));
  win.contentView.addSubview(v);

  const spinner = $.NSProgressIndicator.alloc.initWithFrame($.NSMakeRect(20, H - 52, 28, 28));
  spinner.style = $.NSProgressIndicatorStyleSpinning;
  spinner.startAnimation(null);
  v.addSubview(spinner);

  const kopf = $.NSTextField.labelWithString(titel);
  kopf.frame = $.NSMakeRect(60, H - 48, B - 80, 22);
  kopf.font = $.NSFont.boldSystemFontOfSize(15);
  v.addSubview(kopf);

  const zeit = $.NSTextField.labelWithString('');
  zeit.frame = $.NSMakeRect(60, H - 68, B - 80, 18);
  zeit.font = $.NSFont.systemFontOfSize(11);
  zeit.textColor = $.NSColor.secondaryLabelColor;
  v.addSubview(zeit);

  // Steps (from the status file: one line per step, "✓ ..." = done, "⏳ ..." = running)
  const schritte = $.NSTextField.wrappingLabelWithString('');
  schritte.frame = $.NSMakeRect(24, 168, B - 48, 104);
  schritte.font = $.NSFont.systemFontOfSize(12.5);
  v.addSubview(schritte);

  // Live output (the last lines from start.log), like in Terminal
  const scroll = $.NSScrollView.alloc.initWithFrame($.NSMakeRect(20, 20, B - 40, 138));
  scroll.hasVerticalScroller = true;
  scroll.borderType = $.NSBezelBorder;
  const tv = $.NSTextView.alloc.initWithFrame($.NSMakeRect(0, 0, B - 44, 138));
  tv.editable = false;
  tv.font = $.NSFont.monospacedSystemFontOfSizeWeight(10, 0);
  tv.textColor = $.NSColor.colorWithCalibratedWhiteAlpha(0.85, 1);
  tv.backgroundColor = $.NSColor.colorWithCalibratedWhiteAlpha(0.12, 1);
  scroll.documentView = tv;
  v.addSubview(scroll);

  return { win: win, fortschritt: v, zeit: zeit, schritte: schritte, tv: tv };
}

const WAHL_TEXT =
  'How would you like to set up Solid Edge?\n\n' +
  'INSTALLED\nWine is placed inside the app, and the Windows environment with your Solid Edge settings goes into ' +
  '~/Library/Application Support/SolidEdge2026. Updating the app preserves your settings. ' +
  'An uninstaller ("Solid Edge deinstallieren") is placed next to the app.\n\n' +
  'PORTABLE\nEverything lives inside the app, leaving nothing outside – deleting the app removes everything. ' +
  'Updating the app resets Solid Edge settings. Your drawings in Mac folders are kept. ' +
  'After copying to another Mac, the first launch takes a long time (macOS verifies all 13 GB).';

// Process events (clicks, keystrokes), waiting up to <sek> seconds.
function ereignisse(app, sek) {
  const bis = $.NSDate.dateWithTimeIntervalSinceNow(sek);
  for (;;) {
    const ev = app.nextEventMatchingMaskUntilDateInModeDequeue($.NSEventMaskAny, bis, $.NSDefaultRunLoopMode, true);
    if (!ev || ev.isNil()) break;
    app.sendEvent(ev);
  }
}

// Clean up the choice temporary folder (only the three files/symlinks, then the empty folder).
function aufraeumen(status, log, wahl) {
  try {
    SA.doShellScript('rm -f ' + [status, log, wahl].map(quoted).join(' ') + '; rmdir ' + quoted(wahl.replace(/\/[^/]*$/, '')));
  } catch (e) {}
}

// Last n lines of a file (status: all lines); strip control characters and blank lines.
function lesen(pfad, n) {
  if (!pfad) return '';
  try {
    const cmd = n === 1 ? 'cat ' : 'tail -c 20000 ';
    const t = SA.doShellScript(cmd + quoted(pfad) + " | tr -d '\\r' | grep -v '^[[:space:]]*$'" + (n === 1 ? '' : ' | tail -n ' + n));
    return t.replace(/\x1b\[[0-9;]*m/g, '');
  } catch (e) { return ''; }
}
function quoted(p) { return "'" + p.replace(/'/g, "'\\''") + "'"; }

function prozessLebt(pid) {
  try { SA.doShellScript('kill -0 ' + pid); return true; } catch (e) { return false; }
}

// Make Solid Edge (process <pid>) the active app (only works while the wait window itself is active).
function nachVorn(pid) {
  try {
    const app = $.NSRunningApplication.runningApplicationWithProcessIdentifier(pid);
    if (app && !app.isNil()) app.activateWithOptions($.NSApplicationActivateAllWindows);
  } catch (e) {}
}

// Show wait window and activate our own app. Since macOS 14, only the active app may bring another app – here
// Solid Edge – to the front; this also keeps the window visible without making it "always on top".
function vornZeigen(win) {
  try { SA.activate(); } catch (e) {}
  win.makeKeyAndOrderFront(null);
}

// Visible, large windows (>= 300x150, normal layer) of process <pid>: [{nummer, rahmen}].
function grosseFenster(pid) {
  const ref = $.CGWindowListCopyWindowInfo($.kCGWindowListOptionOnScreenOnly | $.kCGWindowListExcludeDesktopElements, $.kCGNullWindowID);
  const liste = ObjC.deepUnwrap(ObjC.castRefToObject(ref)) || [];
  const nummern = [];
  for (const w of liste) {
    if (w.kCGWindowOwnerPID !== pid || w.kCGWindowLayer !== 0) continue;
    const b = w.kCGWindowBounds || {};
    if ((b.Width || 0) >= 300 && (b.Height || 0) >= 150) nummern.push({ nummer: w.kCGWindowNumber, rahmen: b });
  }
  return nummern;
}
