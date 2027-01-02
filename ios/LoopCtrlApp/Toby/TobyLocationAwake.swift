import CoreLocation
import Foundation

/// Deuxième sécurité pour rester éveillé pendant que Réglages est devant : la position en
/// arrière-plan, comme Locus. Les positions reçues ne sont ni lues, ni gardées, ni envoyées.
@MainActor
final class TobyLocationAwake: NSObject, CLLocationManagerDelegate {
    private var manager: CLLocationManager?

    /// iOS ferme l'app si on demande la position en arrière-plan sans que l'app qui porte Toby y ait droit.
    private static let allowed: Bool = {
        let info = (TobyHost.container ?? .main).infoDictionary ?? [:]
        return (info["UIBackgroundModes"] as? [String] ?? []).contains("location") && info["NSLocationWhenInUseUsageDescription"] != nil
    }()

    func start() {
        guard Self.allowed, manager == nil else { return }
        let manager = CLLocationManager()
        manager.desiredAccuracy = kCLLocationAccuracyThreeKilometers
        manager.pausesLocationUpdatesAutomatically = false
        manager.delegate = self   // répond aussitôt avec l'autorisation en cours
        self.manager = manager
    }

    func stop() {
        manager?.stopUpdatingLocation()
        manager?.delegate = nil
        manager = nil
    }

    nonisolated func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) {
        switch manager.authorizationStatus {
        case .notDetermined: manager.requestWhenInUseAuthorization()
        case .authorizedAlways, .authorizedWhenInUse:
            manager.allowsBackgroundLocationUpdates = true
            manager.startUpdatingLocation()
            loopctrlLog("Maintien par la position : actif")
        default: loopctrlLog("Maintien par la position : refusé")
        }
    }

    nonisolated func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {}
    nonisolated func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {}
}
