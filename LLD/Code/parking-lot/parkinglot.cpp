#include <iostream>
#include <set>
#include <string>

using namespace std;

class ParkingLot {

    int totalBikeSpots, totalCarSpots;
    int avlBikeSpots, avlCarSpots;

    set<string> parkedCars, parkedBikes;

public:
    ParkingLot(int bikeSpots, int carSpots) {
        this->totalBikeSpots = bikeSpots;
        this->totalCarSpots = carSpots;
        avlCarSpots = carSpots;
        avlBikeSpots = bikeSpots;
    }

    void park(string type, string plate) {
        if (parkedCars.count(plate) || parkedBikes.count(plate)) {
            cout << "ERROR ALREADY_PARKED " << plate << endl;
            return;
        }

        if (type == "CAR") {
            if (avlCarSpots > 0) {
                parkedCars.insert(plate);
                avlCarSpots--;
                cout << "PARKED " << plate << endl;
            }
            else {
                cout << "FULL " << type << endl;
            }
        }
        else if (type == "BIKE") {
            if (avlBikeSpots > 0) {
                parkedBikes.insert(plate);
                avlBikeSpots--;
                cout << "PARKED " << plate << endl;
            }
            else {
                cout << "FULL " << type << endl;
            }
        }
    }

    void leave(string plate, int hours) {
        if (!parkedCars.count(plate) && !parkedBikes.count(plate)) {
            cout << "ERROR NOT_PARKED " << plate << endl;
            return;
        }

        if (hours < 1) {
            cout << "ERROR INVALID_HOURS " << plate << endl;
            return;
        }

        if (parkedBikes.count(plate)) {
            avlBikeSpots++;
            parkedBikes.erase(plate);
            cout << "PAID " << plate << " " << hours * 10 << endl;
            return;
        }

        if (parkedCars.count(plate)) {
            avlCarSpots++;
            parkedCars.erase(plate);
            cout << "PAID " << plate << " " << hours * 20 << endl;
            return;
        }
    }

    void status() {
        cout << "FREE BIKE " << avlBikeSpots << " CAR " << avlCarSpots << endl;
    }
};

int main() {
    int bikeSpots, carSpots, n;
    cin >> bikeSpots >> carSpots >> n;

    ParkingLot lot(bikeSpots, carSpots);

    for (int i = 0; i < n; i++) {
        string command;
        cin >> command;

        if (command == "PARK") {
            string type, plate;
            cin >> type >> plate;
            lot.park(type, plate);
        }
        else if (command == "LEAVE") {
            string plate;
            int hours;
            cin >> plate >> hours;
            lot.leave(plate, hours);
        }
        else if (command == "STATUS") {
            lot.status();
        }
    }

    return 0;
}
