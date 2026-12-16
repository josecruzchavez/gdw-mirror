import AppKit
import Foundation

struct DisplayOption: Identifiable, Hashable {
    let id: UInt32
    let name: String
    let width: Int
    let height: Int
}

struct NDISource: Identifiable, Hashable {
    let name: String
    let url: String
    var id: String { "\(name)|\(url)" }
}

struct ScaleOption: Identifiable {
    let id: String
    let label: String
}

final class LineBuffer {
    private var data = Data()
    func append(_ chunk: Data, emit: @escaping (String) -> Void) {
        data.append(chunk)
        while let index = data.firstIndex(of: 0x0A) {
            let lineData = data[data.startIndex..<index]
            data.removeSubrange(data.startIndex...index)
            if let line = String(data: lineData, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines), !line.isEmpty {
                emit(line)
            }
        }
    }
}

final class DiagnosticStore {
    let directory: URL
    private let queue = DispatchQueue(label: "mx.gdw.mirror.diagnostics")
    private let isoFormatter: ISO8601DateFormatter

    init() {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("Library/Application Support")
        directory = base.appendingPathComponent("GDW Mirror/diagnostics", isDirectory: true)
        isoFormatter = ISO8601DateFormatter()
        isoFormatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
    }

    func write(_ source: String, _ event: String, _ details: [String: Any] = [:]) {
        var payload: [String: Any] = [
            "timestamp": isoFormatter.string(from: Date()),
            "processId": ProcessInfo.processInfo.processIdentifier,
            "source": source,
            "event": event,
        ]
        for (key, value) in details { payload[key] = value }
        guard let data = try? JSONSerialization.data(withJSONObject: payload, options: [.sortedKeys]) else { return }
        queue.async { [directory] in
            try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            let file = directory.appendingPathComponent("diagnostics-\(source).jsonl")
            let backup = URL(fileURLWithPath: file.path + ".1")
            let attrs = try? FileManager.default.attributesOfItem(atPath: file.path)
            let size = (attrs?[.size] as? NSNumber)?.intValue ?? 0
            if size > 5 * 1024 * 1024 {
                try? FileManager.default.removeItem(at: backup)
                try? FileManager.default.moveItem(at: file, to: backup)
            }
            var line = data
            line.append(0x0A)
            if !FileManager.default.fileExists(atPath: file.path) {
                FileManager.default.createFile(atPath: file.path, contents: nil)
            }
            if let handle = try? FileHandle(forWritingTo: file) {
                _ = try? handle.seekToEnd()
                try? handle.write(contentsOf: line)
                try? handle.close()
            }
        }
    }

    func combinedText() -> String {
        guard let files = try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil) else {
            return ""
        }
        let jsonl = files.filter { $0.pathExtension == "jsonl" }.sorted { $0.lastPathComponent < $1.lastPathComponent }
        return jsonl.map { file in
            let content = (try? String(contentsOf: file, encoding: .utf8)) ?? ""
            return "# \(file.lastPathComponent)\n\(content)"
        }.joined(separator: "\n")
    }
}

@MainActor
final class MirrorModel: ObservableObject {
    @Published var displays: [DisplayOption] = []
    @Published var selectedDisplayID: UInt32?
    @Published var sources: [NDISource] = []
    @Published var sharing = false
    @Published var starting = false
    @Published var status = "Listo"
    @Published var error: String?
    @Published var audio = false
    @Published var fps = 60
    @Published var scaleMode = "native"
    @Published var viewing: String?
    @Published var videoWidth = 0
    @Published var videoHeight = 0
    @Published var connections = 0

    let hostName: String
    let fpsOptions = [30, 60, 90]
    let scaleOptions = [
        ScaleOption(id: "native", label: "Nativa · resolución completa"),
        ScaleOption(id: "logical", label: "Renderizada 1x · resolución lógica"),
        ScaleOption(id: "half", label: "Escalada a la mitad"),
        ScaleOption(id: "hd", label: "Escalada a 1080p"),
    ]
    let diagnostics = DiagnosticStore()

    private var discoverProc: Process?
    private var discoverInput: Pipe?
    private var discoverRestart: DispatchWorkItem?
    private var sendProc: Process?
    private var sendInput: Pipe?
    private var sendRestart: DispatchWorkItem?
    private var viewProc: Process?
    private var quitting = false

    init() {
        hostName = (Host.current().localizedName ?? ProcessInfo.processInfo.hostName)
            .replacingOccurrences(of: ".local", with: "")
    }

    var helperURL: URL {
        let fm = FileManager.default
        if let resources = Bundle.main.resourceURL {
            let bundled = resources.appendingPathComponent("native/macos/gdw-ndi-helper")
            if fm.isExecutableFile(atPath: bundled.path) { return bundled }
        }
        let dev = URL(fileURLWithPath: fm.currentDirectoryPath).appendingPathComponent("native/bin/macos/gdw-ndi-helper")
        if fm.isExecutableFile(atPath: dev.path) { return dev }
        return URL(fileURLWithPath: "/usr/local/bin/gdw-ndi-helper")
    }

    func start() {
        diagnostics.write("app", "session-start", ["version": "2.0.0", "platform": "macOS"])
        refreshDisplays()
        applyEthernetPriority()
        startDiscovery()
    }

    func shutdown() {
        quitting = true
        discoverRestart?.cancel()
        sendRestart?.cancel()
        stopDiscovery()
        if let pipe = sendInput {
            pipe.fileHandleForWriting.write(Data("stop\n".utf8))
        }
        sendProc?.terminate()
        viewProc?.terminate()
    }

    func quit() {
        shutdown()
        NSApp.terminate(nil)
    }

    private func runCommand(_ path: String, _ args: [String]) -> String {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = args
        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = Pipe()
        do {
            try process.run()
            let data = pipe.fileHandleForReading.readDataToEndOfFile()
            process.waitUntilExit()
            return String(data: data, encoding: .utf8) ?? ""
        } catch {
            return ""
        }
    }

    private func attachJSONLines(_ pipe: Pipe, _ handler: @escaping @MainActor ([String: Any]) -> Void) {
        let buffer = LineBuffer()
        pipe.fileHandleForReading.readabilityHandler = { handle in
            let data = handle.availableData
            if data.isEmpty { return }
            buffer.append(data) { line in
                guard let lineData = line.data(using: .utf8),
                      let object = try? JSONSerialization.jsonObject(with: lineData) as? [String: Any] else { return }
                DispatchQueue.main.async {
                    handler(object)
                }
            }
        }
    }

    private func drainStderr(_ pipe: Pipe, source: String) {
        let buffer = LineBuffer()
        pipe.fileHandleForReading.readabilityHandler = { handle in
            let data = handle.availableData
            if data.isEmpty { return }
            buffer.append(data) { line in
                self.diagnostics.write(source, "stderr", ["text": line])
            }
        }
    }

    private func launchHelper(arguments: [String], source: String, onLine: @escaping @MainActor ([String: Any]) -> Void, onExit: @escaping @MainActor (Process) -> Void) -> (Process, Pipe, Pipe)? {
        let process = Process()
        process.executableURL = helperURL
        process.arguments = arguments
        let output = Pipe()
        let input = Pipe()
        let errorPipe = Pipe()
        process.standardOutput = output
        process.standardInput = input
        process.standardError = errorPipe
        attachJSONLines(output, onLine)
        drainStderr(errorPipe, source: source)
        process.terminationHandler = { finished in
            DispatchQueue.main.async {
                onExit(finished)
            }
        }
        do {
            try process.run()
        } catch {
            self.error = "No se encontró el helper NDI: \(error.localizedDescription)"
            return nil
        }
        return (process, input, output)
    }

    // MARK: - Displays

    func refreshDisplays() {
        let result = runCommand(helperURL.path, ["displays"])
        guard let data = result.data(using: .utf8),
              let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let raw = object["displays"] as? [[String: Any]] else { return }
        var list: [DisplayOption] = []
        for item in raw {
            guard let id = (item["id"] as? NSNumber)?.uint32Value,
                  let name = item["name"] as? String,
                  let width = (item["width"] as? NSNumber)?.intValue,
                  let height = (item["height"] as? NSNumber)?.intValue else { continue }
            list.append(DisplayOption(id: id, name: name, width: width, height: height))
        }
        displays = list
        if selectedDisplayID == nil || !list.contains(where: { $0.id == selectedDisplayID }) {
            selectedDisplayID = list.first?.id
        }
        diagnostics.write("capture", "displays-refreshed", ["count": list.count])
    }

    // MARK: - Ethernet priority

    private func applyEthernetPriority() {
        guard let ports = Optional(runCommand("/usr/sbin/networksetup", ["-listallhardwareports"])) else { return }
        var devices: [String] = []
        for block in ports.components(separatedBy: "\n\n") {
            let lines = block.components(separatedBy: "\n")
            var port = ""
            var device = ""
            for line in lines {
                if line.hasPrefix("Hardware Port:") {
                    port = line.replacingOccurrences(of: "Hardware Port:", with: "").trimmingCharacters(in: .whitespaces)
                } else if line.hasPrefix("Device:") {
                    device = line.replacingOccurrences(of: "Device:", with: "").trimmingCharacters(in: .whitespaces)
                }
            }
            guard !device.isEmpty else { continue }
            let lower = port.lowercased()
            if lower.contains("wi-fi") || lower.contains("thunderbolt") || lower.contains("bridge") || lower.contains("bluetooth") || lower.contains("wireguard") { continue }
            if lower.contains("ethernet") || lower.contains("lan") { devices.append(device) }
        }
        var addresses: [String] = []
        for device in devices {
            let address = runCommand("/usr/sbin/ipconfig", ["getifaddr", device]).trimmingCharacters(in: .whitespacesAndNewlines)
            if !address.isEmpty && !addresses.contains(address) { addresses.append(address) }
        }
        let fm = FileManager.default
        let configURL = URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("ndi-config.v1.json")
        let stateURL: URL = {
            let base = fm.urls(for: .applicationSupportDirectory, in: .userDomainMask).first ?? URL(fileURLWithPath: NSHomeDirectory())
            return base.appendingPathComponent("GDW Mirror/ndi-ethernet-priority.json")
        }()
        var state: [String: Any] = ["applied": false]
        if let data = try? Data(contentsOf: stateURL),
           let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
            state = object
        }
        if addresses.isEmpty {
            if state["applied"] as? Bool == true {
                if let previous = state["previous"] as? String {
                    try? previous.write(to: configURL, atomically: true, encoding: .utf8)
                } else {
                    try? fm.removeItem(at: configURL)
                }
                let next: [String: Any] = ["applied": false]
                if let data = try? JSONSerialization.data(withJSONObject: next, options: [.prettyPrinted]) {
                    try? fm.createDirectory(at: stateURL.deletingLastPathComponent(), withIntermediateDirectories: true)
                    try? data.write(to: stateURL)
                }
                diagnostics.write("network", "ethernet-priority-restored")
            }
            return
        }
        var previous = state["previous"] as? String
        if state["applied"] as? Bool != true {
            previous = (try? String(contentsOf: configURL, encoding: .utf8))
        }
        var config: [String: Any] = [:]
        if let previous, let data = previous.data(using: .utf8),
           let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
            config = object
        }
        var ndi = config["ndi"] as? [String: Any] ?? [:]
        var adapters = ndi["adapters"] as? [String: Any] ?? [:]
        adapters["allowed"] = addresses
        ndi["adapters"] = adapters
        config["ndi"] = ndi
        if let data = try? JSONSerialization.data(withJSONObject: config, options: [.prettyPrinted, .sortedKeys]) {
            try? data.write(to: configURL)
        }
        let nextState: [String: Any] = ["applied": true, "previous": previous ?? NSNull()]
        if let data = try? JSONSerialization.data(withJSONObject: nextState, options: [.prettyPrinted]) {
            try? fm.createDirectory(at: stateURL.deletingLastPathComponent(), withIntermediateDirectories: true)
            try? data.write(to: stateURL)
        }
        diagnostics.write("network", "ethernet-priority-applied", ["addresses": addresses])
    }

    // MARK: - Discovery

    func startDiscovery() {
        guard discoverProc == nil, !quitting else { return }
        applyEthernetPriority()
        var result: (Process, Pipe, Pipe)?
        result = launchHelper(arguments: ["discover"], source: "discovery", onLine: { [weak self] message in
            guard let self else { return }
            if message["type"] as? String == "sources", let raw = message["sources"] as? [[String: Any]] {
                self.sources = raw.compactMap { item in
                    guard let name = item["name"] as? String else { return nil }
                    let localPrefixes = [self.hostName.uppercased() + " (", self.hostName.uppercased() + ".LOCAL ("]
                    if localPrefixes.contains(where: { name.uppercased().hasPrefix($0) }) { return nil }
                    return NDISource(name: name, url: item["url"] as? String ?? "")
                }
            } else if message["type"] as? String == "error" {
                self.error = message["error"] as? String ?? "Error de descubrimiento NDI"
            }
        }, onExit: { [weak self] finished in
            guard let self, self.discoverProc === finished else { return }
            self.discoverProc = nil
            self.discoverInput = nil
            if self.quitting { return }
            let restart = DispatchWorkItem { [weak self] in self?.startDiscovery() }
            self.discoverRestart = restart
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5, execute: restart)
        })
        guard let (process, input, _) = result else { return }
        discoverProc = process
        discoverInput = input
        diagnostics.write("discovery", "helper-started")
    }

    func stopDiscovery() {
        discoverRestart?.cancel()
        discoverRestart = nil
        if let process = discoverProc {
            discoverProc = nil
            discoverInput = nil
            process.terminate()
        }
    }

    func refreshSources() {
        stopDiscovery()
        sources = []
        startDiscovery()
    }

    // MARK: - Sharing

    func toggleShare() {
        if sharing || starting { stopSharing() } else { startSharing() }
    }

    func startSharing() {
        guard !sharing, !starting, sendProc == nil else { return }
        guard let displayID = selectedDisplayID else {
            error = "No hay ninguna pantalla disponible para compartir."
            return
        }
        error = nil
        starting = true
        status = "Iniciando captura NDI…"
        var arguments = ["send", "--display-id", String(displayID), "--fps", String(fps), "--scale", scaleMode]
        if audio { arguments.append("--audio") }
        var result: (Process, Pipe, Pipe)?
        result = launchHelper(arguments: arguments, source: "sender", onLine: { [weak self] message in
            guard let self else { return }
            let type = message["type"] as? String
            if type == "started" {
                self.starting = false
                self.sharing = true
                self.videoWidth = (message["width"] as? NSNumber)?.intValue ?? 0
                self.videoHeight = (message["height"] as? NSNumber)?.intValue ?? 0
                self.status = "Compartiendo \(self.videoWidth)×\(self.videoHeight) @ \(message["fps"] ?? "") fps"
                self.diagnostics.write("sender", "started", [
                    "source": message["source"] as? String ?? "",
                    "width": self.videoWidth, "height": self.videoHeight,
                    "fps": message["fps"] ?? 0, "displayId": displayID,
                ])
            } else if type == "stats" {
                self.videoWidth = (message["width"] as? NSNumber)?.intValue ?? self.videoWidth
                self.videoHeight = (message["height"] as? NSNumber)?.intValue ?? self.videoHeight
                self.connections = (message["connections"] as? NSNumber)?.intValue ?? 0
                self.status = "Compartiendo · \(self.videoWidth)×\(self.videoHeight) @ \(message["fps"] ?? "") fps · \(self.connections) receptor(es)"
                self.diagnostics.write("sender", "stats", [
                    "width": self.videoWidth, "height": self.videoHeight,
                    "fps": message["fps"] ?? 0, "connections": self.connections,
                ])
            } else if type == "error" {
                self.error = message["error"] as? String ?? "Error de captura NDI"
                self.starting = false
                self.sharing = false
            }
        }, onExit: { [weak self] finished in
            guard let self, self.sendProc === finished else { return }
            self.sendProc = nil
            self.sendInput = nil
            self.starting = false
            self.sharing = false
            self.videoWidth = 0
            self.videoHeight = 0
            self.connections = 0
            if self.error == nil { self.status = "Sin compartir" }
        })
        guard let (process, input, _) = result else {
            starting = false
            return
        }
        sendProc = process
        sendInput = input
        diagnostics.write("sender", "helper-started", ["displayId": displayID])
    }

    func stopSharing() {
        if let input = sendInput {
            input.fileHandleForWriting.write(Data("stop\n".utf8))
        }
    }

    private func restartSharingIfNeeded() {
        guard sharing || starting else { return }
        sendRestart?.cancel()
        stopSharing()
        let item = DispatchWorkItem { [weak self] in self?.startSharing() }
        sendRestart = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.8, execute: item)
    }

    func setDisplay(_ id: UInt32?) {
        guard id != selectedDisplayID else { return }
        selectedDisplayID = id
        restartSharingIfNeeded()
    }

    func setFps(_ value: Int) {
        guard value != fps else { return }
        fps = value
        restartSharingIfNeeded()
    }

    func setScaleMode(_ value: String) {
        guard value != scaleMode else { return }
        scaleMode = value
        restartSharingIfNeeded()
    }

    func setAudio(_ value: Bool) {
        guard value != audio else { return }
        audio = value
        restartSharingIfNeeded()
    }

    // MARK: - Viewer

    func view(source: NDISource) {
        if sharing || starting {
            error = "Detén la compartición antes de ver una pantalla remota."
            return
        }
        if let previous = viewProc {
            viewProc = nil
            previous.terminate()
        }
        error = nil
        viewing = source.name
        status = "Conectando con \(source.name)…"
        var result: (Process, Pipe, Pipe)?
        result = launchHelper(arguments: ["view", "--name", source.name, "--url", source.url], source: "viewer", onLine: { [weak self] message in
            guard let self else { return }
            let type = message["type"] as? String
            if type == "status" {
                let state = message["state"] as? String ?? ""
                if state == "reconnecting" {
                    self.status = "Reconectando con \(source.name)…"
                } else if state == "connected" {
                    self.status = "Viendo \(source.name)"
                } else if state == "ended" {
                    self.status = "La conexión con la transmisión ya no existe"
                } else if state == "connecting" {
                    self.status = "Conectando con \(source.name)…"
                }
                self.diagnostics.write("viewer", "status", ["source": source.name, "state": state])
            } else if type == "started" {
                self.status = "Viendo \(message["name"] as? String ?? source.name)"
            } else if type == "stats" {
                self.diagnostics.write("viewer", "stats", [
                    "source": source.name,
                    "fps": message["fps"] ?? 0,
                    "width": message["width"] ?? 0,
                    "height": message["height"] ?? 0,
                    "audio": message["audio"] ?? false,
                    "renderMs": message["renderMs"] ?? 0,
                    "captureMs": message["captureMs"] ?? 0,
                    "sourceFps": message["sourceFps"] ?? 0,
                    "queue": message["queue"] ?? 0,
                    "network": message["network"] as? String ?? "",
                ])
                self.status = "Viendo \(source.name) · \(message["width"] ?? 0)×\(message["height"] ?? 0) @ \(message["fps"] ?? 0) fps"
            } else if type == "error" {
                self.error = message["error"] as? String ?? "Error del visor NDI"
                self.diagnostics.write("viewer", "error", ["error": self.error ?? ""])
            }
        }, onExit: { [weak self] finished in
            guard let self, self.viewProc === finished else { return }
            self.viewProc = nil
            self.viewing = nil
            self.status = self.sharing ? self.status : "Listo"
        })
        guard let (process, input, _) = result else { return }
        viewProc = process
        // keep stdin pipe alive while viewer runs
        viewInput = input
    }

    private var viewInput: Pipe?

    // MARK: - Tools / URLs

    func openURL(_ urlString: String) {
        guard let url = URL(string: urlString) else { return }
        NSWorkspace.shared.open(url)
    }

    func openDiagnosticsFolder() {
        try? FileManager.default.createDirectory(at: diagnostics.directory, withIntermediateDirectories: true)
        NSWorkspace.shared.open(diagnostics.directory)
    }

    func copyDiagnostics() {
        let text = diagnostics.combinedText()
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString("GDW Mirror diagnostics — \(diagnostics.directory.path)\n\n\(text.isEmpty ? "Sin registros todavía." : text)", forType: .string)
        status = "Diagnóstico copiado al portapapeles"
    }

    func openPermissions() {
        if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture") {
            NSWorkspace.shared.open(url)
        }
    }
}
