import AppKit
import UniformTypeIdentifiers

struct Extractor {
    private let pythonPath = [
        "/opt/homebrew/bin", "/usr/local/bin",
        "/Library/Frameworks/Python.framework/Versions/Current/bin", "/usr/bin", "/bin"
    ]

    struct Estimate {
        let bpm: String
        let bars: String
        let guidance: String
    }

    struct Failure: LocalizedError {
        let message: String
        var errorDescription: String? { message }
    }

    private func run(_ arguments: [String]) throws -> String {
        guard let script = Bundle.main.url(forResource: "groove_extract", withExtension: "py") else {
            throw Failure(message: "Groover Extract is missing its WAV extractor. Rebuild the app.")
        }
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        process.arguments = ["python3", script.path] + arguments
        var env = ProcessInfo.processInfo.environment
        env["PATH"] = (pythonPath + [env["PATH"] ?? ""]).joined(separator: ":")
        process.environment = env

        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = pipe
        try process.run()
        let output = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
            .trimmingCharacters(in: .whitespacesAndNewlines)
        process.waitUntilExit()
        guard process.terminationStatus == 0 else {
            throw Failure(message: output.isEmpty ? "Groover Extract could not read the WAV." : output)
        }
        return output
    }

    func inspect(_ wav: URL) throws -> Estimate {
        let fields = try run(["--inspect", wav.path]).components(separatedBy: "\t")
        guard fields.count == 4 else {
            throw Failure(message: "Groover Extract could not read the tempo estimate.")
        }
        return Estimate(bpm: fields[0], bars: fields[1], guidance: fields[3])
    }

    func save(_ wav: URL, bpm: String, bars: String, downbeat: String, in output: URL) throws -> String {
        var args = [wav.path, "--bpm", bpm, "--bars", bars, "--output-dir", output.path]
        let offset = downbeat.trimmingCharacters(in: .whitespacesAndNewlines)
        if !offset.isEmpty {
            args += ["--downbeat-ms", offset]
        }
        return try run(args)
    }
}

@MainActor
final class Droplet: NSObject, NSApplicationDelegate {
    private var openedFiles = false
    private let extractor = Extractor()

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.activate()
        // Finder delivers an initial open-files event as the app starts.
        // Offer a file picker if it was opened by itself.
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) {
            guard !self.openedFiles else { return }
            let picker = NSOpenPanel()
            picker.message = "Choose a drum-loop WAV, or drop one on the Groover Extract icon."
            picker.allowedContentTypes = [.wav]
            if picker.runModal() == .OK, let url = picker.url {
                self.extract(url)
            }
            NSApp.terminate(nil)
        }
    }

    func application(_ sender: NSApplication, openFiles files: [String]) {
        openedFiles = true
        NSApp.activate()
        for path in files {
            extract(URL(fileURLWithPath: path))
        }
        sender.reply(toOpenOrPrint: .success)
        sender.terminate(nil)
    }

    private func row(_ title: String, _ control: NSView) -> NSView {
        let label = NSTextField(labelWithString: title)
        label.widthAnchor.constraint(equalToConstant: 103).isActive = true
        let row = NSStackView(views: [label, control])
        row.alignment = .centerY
        row.spacing = 8
        return row
    }

    private func extract(_ wav: URL) {
        do {
            let estimate = try extractor.inspect(wav)
            let folder = try FileManager.default.url(for: .documentDirectory, in: .userDomainMask,
                                                     appropriateFor: nil, create: false)
                .appendingPathComponent("MPC Grooves", isDirectory: true)
            let bpm = NSTextField(string: estimate.bpm)
            let bars = NSPopUpButton()
            bars.addItems(withTitles: ["1", "2", "4"])
            bars.selectItem(withTitle: estimate.bars)
            let downbeat = NSTextField(string: "")
            downbeat.placeholderString = "Auto"
            for control in [bpm, bars, downbeat] as [NSView] {
                control.widthAnchor.constraint(equalToConstant: 110).isActive = true
            }

            let form = NSStackView(views: [row("Tempo in BPM", bpm), row("Bars", bars), row("Downbeat in ms", downbeat)])
            form.orientation = .vertical
            form.alignment = .leading
            form.spacing = 8
            form.frame = NSRect(x: 0, y: 0, width: 250, height: 88)

            let dialog = NSAlert()
            dialog.messageText = "Extract Groove"
            dialog.informativeText = wav.lastPathComponent + "\n" + estimate.guidance
            dialog.accessoryView = form
            dialog.addButton(withTitle: "Save Groove")
            dialog.addButton(withTitle: "Cancel")
            while dialog.runModal() == .alertFirstButtonReturn {
                do {
                    let report = try extractor.save(wav, bpm: bpm.stringValue, bars: bars.titleOfSelectedItem ?? "1",
                                                    downbeat: downbeat.stringValue, in: folder)
                    show("Groove saved", report)
                    return
                } catch {
                    show("Check the groove settings", error.localizedDescription)
                }
            }
        } catch {
            show("Groover Extract", error.localizedDescription)
        }
    }

    private func show(_ title: String, _ message: String) {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = message
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }
}

@main
enum GrooveExtract {
    @MainActor static func main() {
        let args = CommandLine.arguments
        if args.count == 6 && args[1] == "--test" {
            let extractor = Extractor()
            let wav = URL(fileURLWithPath: args[2])
            do {
                let guess = try extractor.inspect(wav)
                print(guess.bpm + "\t" + guess.bars)
                print(try extractor.save(wav, bpm: args[3], bars: args[4], downbeat: "",
                                         in: URL(fileURLWithPath: args[5], isDirectory: true)))
            } catch {
                FileHandle.standardError.write(Data((error.localizedDescription + "\n").utf8))
                exit(1)
            }
            return
        }
        let app = NSApplication.shared
        let delegate = Droplet()
        app.delegate = delegate
        app.setActivationPolicy(.regular)
        withExtendedLifetime(delegate) { app.run() }
    }
}
