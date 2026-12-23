#include <iostream>
#include <map>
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

    map<string, ParkingArea> areas;   // type name -> its area

public:
    ParkingLot(int bikeSpots, int carSpots, int truckSpots, int busSpots) {
        areas["BIKE"].freeSpots = bikeSpots;
        areas["CAR"].freeSpots = carSpots;
        areas["TRUCK"].freeSpots = truckSpots;
        areas["BUS"].freeSpots = busSpots;

        areas["BIKE"].rate = 10;
        areas["CAR"].rate = 20;
        areas["TRUCK"].rate = 40;
        areas["BUS"].rate = 60;
    }

    void park(string type, string plate) {
        for (auto& [name, area] : areas) {
            if (area.parked.count(plate)) {
                cout << "ERROR ALREADY_PARKED " << plate << endl;
                return;
            }
        }

        ParkingArea& area = areas[type];

        if (area.freeSpots > 0) {
            area.park(plate);
            cout << "PARKED " << plate << endl;
        }
        else {
            cout << "FULL " << type << endl;
        }
    }

    void leave(string plate, int hours, string day) {
        for (auto& [name, area] : areas) {
            if (area.parked.count(plate)) {
                if (hours < 1) {
                    cout << "ERROR INVALID_HOURS " << plate << endl;
                    return;
                }

                area.leave(plate);
                if (day == "WEEKDAY") {
                    cout << "PAID " << plate << " " << hours * area.rate << endl;
                }
                else if (day == "WEEKEND"){
                    cout << "PAID " << plate << " " << 2 * hours * area.rate << endl;
                }
                else if (day == "HOLIDAY"){
                    cout << "PAID " << plate << " " << (hours-1) * area.rate << endl;
                }
                return;
            }
        }

        cout << "ERROR NOT_PARKED " << plate << endl;
    }

    void status() {
        cout << "FREE BIKE " << areas["BIKE"].freeSpots
             << " CAR " << areas["CAR"].freeSpots
             << " TRUCK " << areas["TRUCK"].freeSpots 
             << " BUS " << areas["BUS"].freeSpots << endl;
    }
};

int main() {
    int bikeSpots, carSpots, truckSpots, busSpots, n;
    cin >> bikeSpots >> carSpots >> truckSpots >> busSpots >> n;

    ParkingLot lot(bikeSpots, carSpots, truckSpots, busSpots);

    for (int i = 0; i < n; i++) {
        string command;
        cin >> command;

        if (command == "PARK") {
            string type, plate;
            cin >> type >> plate;
            lot.park(type, plate);
        }
        else if (command == "LEAVE") {
            string plate, day;
            int hours;
            cin >> plate >> hours >> day;
            lot.leave(plate, hours, day);
        }
        else if (command == "STATUS") {
            lot.status();
        }
    }

    return 0;
}
