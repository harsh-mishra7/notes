#include <iostream>
#include <set>
#include <string>

using namespace std;

class ParkingArea {
public:
    int freeSpots;
    int rate;
    set<string> parked;

    void park(string plate) {
        parked.insert(plate);
        freeSpots--;
    }

    void leave(string plate) {
        parked.erase(plate);
        freeSpots++;
    }
};


class ParkingLot {

    // int totalBikeSpots, totalCarSpots, totalTruckSpots;
    // int avlBikeSpots, avlCarSpots, avlTruckSpots;

    // set<string> parkedCars, parkedBikes, parkedTrucks;


    ParkingArea Bike;
    ParkingArea Car;
    ParkingArea Truck;



public:
    ParkingLot(int bikeSpots, int carSpots, int truckSpots) {
        // this->totalBikeSpots = bikeSpots;
        // this->totalCarSpots = carSpots;
        // this->totalTruckSpots = truckSpots;
        // avlCarSpots = carSpots;
        // avlBikeSpots = bikeSpots;
        // avlTruckSpots = truckSpots;

        Bike.freeSpots = bikeSpots;
        Car.freeSpots = carSpots;
        Truck.freeSpots =  truckSpots;
    }

    void park(string type, string plate) {
        if (Bike.parked.count(plate) || Car.parked.count(plate) || Truck.parked.count(plate)) {
            cout << "ERROR ALREADY_PARKED " << plate << endl;
            return;
        }

        if (type == "CAR") {
            if (Car.freeSpots > 0) {
                Car.park(plate);
                cout << "PARKED " << plate << endl;
            }
            else {
                cout << "FULL " << type << endl;
            }
        }
        else if (type == "BIKE") {
            if (Bike.freeSpots > 0) {
                Bike.park(plate);
                cout << "PARKED " << plate << endl;
            }
            else {
                cout << "FULL " << type << endl;
            }
        }
        else if (type == "TRUCK"){
            if (Truck.freeSpots > 0) {
                Truck.park(plate);
                cout << "PARKED " << plate << endl;
            }
            else {
                cout << "FULL " << type << endl;
            }
        }
    }

    void leave(string plate, int hours) {
        if (!Car.parked.count(plate) && !Bike.parked.count(plate) && !Truck.parked.count(plate)) {
            cout << "ERROR NOT_PARKED " << plate << endl;
            return;
        }

        if (hours < 1) {
            cout << "ERROR INVALID_HOURS " << plate << endl;
            return;
        }

        if (Bike.parked.count(plate)) {
            Bike.leave(plate);
            cout << "PAID " << plate << " " << hours * 10 << endl;
            return;
        }

        if (Car.parked.count(plate)) {
            Car.leave(plate);
            cout << "PAID " << plate << " " << hours * 20 << endl;
            return;
        }

        if (Truck.parked.count(plate)) {
            Truck.leave(plate);
            cout << "PAID " << plate << " " << hours * 40 << endl;
            return;
        }
    }

    void status() {
        cout << "FREE BIKE " << Bike.freeSpots << " CAR " << Car.freeSpots << " TRUCK " << Truck.freeSpots << endl;
    }
};

int main() {
    int bikeSpots, carSpots, truckSpots, n;
    cin >> bikeSpots >> carSpots >> truckSpots >> n;

    ParkingLot lot(bikeSpots, carSpots, truckSpots);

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
