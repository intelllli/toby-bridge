import Darwin
import Foundation
import UIKit

/// La boîte noire : dit au lancement suivant comment Toby s'est arrêté.
///
/// Quand iOS ferme une app figée ou trop gourmande, elle ne reçoit aucun signal et ne laisse rien.
/// Ici, un petit fichier partagé avec le noyau garde en continu l'état de l'app, et si le fil principal
/// se fige, ce qu'il était en train de faire est noté pendant qu'il est encore temps.
enum TobyBlackBox {
    /// Ce qui survit à une fermeture brutale.
    private struct State {
        var magic: UInt32 = 0x544F4232
        var clean: Bool = false
        var pairing: Bool = false
        var front: Bool = true
        var stall: Double = 0
        var longest: Double = 0
        var uptime: Double = 0
        var memory: Int32 = 0
    }

    private static let queue = DispatchQueue(label: "toby.boite", qos: .userInitiated)
    private static var box: UnsafeMutablePointer<State>?
    private static var timer: DispatchSourceTimer?
    private static var mainThread: thread_act_t = 0
    private static var started = now()
    private static var lastTick = now()
    private static var sentAt: Double?
    private static var captured = false
    private static var awakeTicks = 0
    /// Appelé quand iOS réveille Toby après l'avoir endormi, avec la durée. À régler au lancement.
    static var onWake: ((Double) -> Void)?
    private static let frames = UnsafeMutablePointer<UInt>.allocate(capacity: 64)

    private static var library: URL { FileManager.default.urls(for: .libraryDirectory, in: .userDomainMask)[0] }
    private static var stallURL: URL { library.appendingPathComponent("toby-fige.txt") }

    static var pairing: Bool {
        get { box?.pointee.pairing ?? false }
        set { box?.pointee.pairing = newValue }
    }

    /// Le moteur occupe le fil principal à sa façon, et a sa propre surveillance : on s'arrête là.
    static func rest() {
        queue.async {
            timer?.cancel()
            timer = nil
            sentAt = nil
            box?.pointee.stall = 0
        }
    }

    /// À appeler sur le fil principal. Renvoie ce qui s'est mal passé la dernière fois, s'il y a lieu.
    static func open() -> String? {
        mainThread = pthread_mach_thread_np(pthread_self())
        let url = library.appendingPathComponent("toby-boite.bin")
        let fd = Darwin.open(url.path, O_RDWR | O_CREAT, 0o600)
        guard fd >= 0 else { return nil }
        defer { close(fd) }
        ftruncate(fd, 4096)
        guard let memory = mmap(nil, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0), memory != MAP_FAILED else { return nil }
        let state = memory.bindMemory(to: State.self, capacity: 1)
        let last = state.pointee, stack = (try? String(contentsOf: stallURL, encoding: .utf8)) ?? ""
        try? FileManager.default.removeItem(at: stallURL)
        state.pointee = State()
        box = state
        watch()

        guard last.magic == State().magic, !last.clean else { return nil }
        let place = last.front ? "au premier plan" : "en arrière-plan"
        let facts = String(format: "%@, après %.0f s, %d Mo, plus long blocage %.1f s", place, last.uptime, last.memory, last.longest)
        if last.stall >= 2 { return String(format: "FIGÉ depuis %.1f s, puis fermé par iOS (%@)\n%@", last.stall, facts, stack) }
        if last.pairing { return "FERMÉ PENDANT L'APPAIRAGE (\(facts))\n\(stack)" }
        return nil
    }

    private static func watch() {
        let center = NotificationCenter.default
        center.addObserver(forName: UIApplication.didEnterBackgroundNotification, object: nil, queue: nil) { _ in box?.pointee.front = false; loopctrlLog("Toby passe derrière, son : \(SilentAudioKeepAlive.shared.state)") }
        center.addObserver(forName: UIApplication.willEnterForegroundNotification, object: nil, queue: nil) { _ in box?.pointee.front = true; loopctrlLog("Toby revient devant") }
        center.addObserver(forName: UIApplication.willTerminateNotification, object: nil, queue: nil) { _ in box?.pointee.clean = true }
        let t = DispatchSource.makeTimerSource(queue: queue)
        t.schedule(deadline: .now() + 0.5, repeating: 0.5, leeway: .milliseconds(50))
        t.setEventHandler { tick() }
        t.resume()
        timer = t
    }

    private static func now() -> Double { Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)) / 1e9 }

    private static func tick() {
        let t = now()
        defer { lastTick = t }
        box?.pointee.uptime = t - started
        box?.pointee.memory = footprint()
        if t - lastTick > 3.5 {
            loopctrlLog("⚠️ Endormi par iOS pendant \(Int(t - lastTick)) s")
            onWake?(t - lastTick)
        }
        // La preuve, dans le journal, que Toby tient pendant que Réglages est devant
        if box?.pointee.pairing == true, box?.pointee.front == false {
            awakeTicks += 1
            if awakeTicks % 10 == 0 { loopctrlLog("Éveillé derrière depuis \(awakeTicks / 2) s, son : \(SilentAudioKeepAlive.shared.state)") }
        } else { awakeTicks = 0 }
        // iOS nous avait endormis : ce temps-là ne compte pas
        if t - lastTick > 2, let sent = sentAt { sentAt = sent + (t - lastTick) }
        if let sent = sentAt {
            box?.pointee.stall = t - sent
            if t - sent >= 1.2, !captured { captured = true; capture(after: t - sent) }
            return
        }
        sentAt = t
        DispatchQueue.main.async {
            let answered = now()
            queue.async {
                guard let sent = sentAt else { return }
                let stall = max(0, answered - sent)
                sentAt = nil
                captured = false
                box?.pointee.stall = 0
                if stall > (box?.pointee.longest ?? 0) { box?.pointee.longest = stall }
                if stall > 0.25 { loopctrlLog("Blocage de l'écran : \(Int(stall * 1000)) ms") }
            }
        }
    }

    private static func footprint() -> Int32 {
        var info = task_vm_info_data_t()
        var count = mach_msg_type_number_t(MemoryLayout<task_vm_info_data_t>.size / MemoryLayout<natural_t>.size)
        let result = withUnsafeMutablePointer(to: &info) {
            $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) { task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &count) }
        }
        return result == KERN_SUCCESS ? Int32(clamping: info.phys_footprint / 1_048_576) : 0
    }

    /// Remonte la pile d'un fil arrêté. N'alloue rien et ne lit que par le noyau : utilisable dans un plantage.
    static func walk(pc: UInt, lr: UInt, fp start: UInt, into frames: UnsafeMutablePointer<UInt>) -> Int {
        frames[0] = pc & 0x7F_FFFF_FFFF
        frames[1] = lr & 0x7F_FFFF_FFFF
        var depth = 2, fp = start, pair: (UInt, UInt) = (0, 0)
        while depth < 64, fp != 0, fp & 7 == 0 {
            var got: vm_size_t = 0
            let ok = withUnsafeMutablePointer(to: &pair) {
                vm_read_overwrite(mach_task_self_, vm_address_t(fp), 16, vm_address_t(UInt(bitPattern: $0)), &got)
            }
            guard ok == KERN_SUCCESS, pair.1 != 0, pair.0 > fp else { break }
            frames[depth] = pair.1 & 0x7F_FFFF_FFFF
            depth += 1
            fp = pair.0
        }
        return depth
    }

    /// Note ce que fait le fil principal. Rien ne doit allouer entre l'arrêt et la reprise du fil.
    private static func capture(after seconds: Double) {
        #if arch(arm64)
        let frames = Self.frames, mainThread = Self.mainThread
        var state = arm_thread_state64_t()
        var size = mach_msg_type_number_t(MemoryLayout<arm_thread_state64_t>.size / MemoryLayout<natural_t>.size)
        var depth = 0
        guard thread_suspend(mainThread) == KERN_SUCCESS else { return }
        let read = withUnsafeMutablePointer(to: &state) {
            $0.withMemoryRebound(to: natural_t.self, capacity: Int(size)) { thread_get_state(mainThread, 6, $0, &size) }
        }
        if read == KERN_SUCCESS {
            depth = walk(pc: UInt(state.__pc), lr: UInt(state.__lr), fp: UInt(state.__fp), into: frames)
        }
        thread_resume(mainThread)
        var lines = [String(format: "--- fil principal, bloqué depuis %.1f s ---", seconds)]
        for i in 0..<depth {
            var info = Dl_info()
            guard let address = UnsafeRawPointer(bitPattern: frames[i]), dladdr(address, &info) != 0, let base = info.dli_fbase else {
                lines.append(String(format: "0x%lx", frames[i])); continue
            }
            let image = info.dli_fname.map { URL(fileURLWithPath: String(cString: $0)).lastPathComponent } ?? "?"
            let name = info.dli_sname.map { String(cString: $0).prefix(90) } ?? ""
            lines.append("\(image) +0x\(String(frames[i] - UInt(bitPattern: base), radix: 16)) \(name)")
        }
        loopctrlLog(lines.joined(separator: "\n"))
        try? (lines.joined(separator: "\n") + "\n").write(to: stallURL, atomically: false, encoding: .utf8)
        #endif
    }
}
