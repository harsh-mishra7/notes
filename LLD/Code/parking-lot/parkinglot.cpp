#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace std;

class PaymentMethod {
public:
    virtual ~PaymentMethod() = default;
    virtual void pay(int amount) = 0;
};

class Refundable {
public:
    virtual ~Refundable() = default;
    virtual void refund(int amount) = 0;
};

class CashPayment : public PaymentMethod {
public:
    void pay(int amount) override {
        cout << "CASH " << amount << endl;
    }
};


class GiftCardPayment : public PaymentMethod {
public:
    void pay(int amount) override {
        cout << "GIFTCARD " << amount << endl;
    }
};

class UPIPayment : public PaymentMethod, public Refundable {
public:
    void pay(int amount) override {
        cout << "UPI " << amount << endl;
    }

    void refund(int amount) override {
        cout << "REFUND UPI " << amount << endl;
    }
};



class WalletPayment : public PaymentMethod, public Refundable {
public:
    void pay(int amount) override {
        cout << "WALLET " << amount << endl;
    }

    void refund(int amount) override {
        cout << "REFUND WALLET " << amount << endl;
    }
};

class CardPayment : public PaymentMethod, public Refundable {
public:
    void pay(int amount) override {
        cout << "CARD " << amount << endl;
    }

    void refund(int amount) override {
        cout << "REFUND CARD " << amount << endl;
    }
};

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


class PricingStrategy {
public:
    virtual ~PricingStrategy() = default;
    virtual int fee(int hours, int rate) = 0;
};


class WeekdayPricing : public PricingStrategy {
public:
    int fee(int hours, int rate) override {
        return hours * rate;
    }
};

class WeekendPricing : public PricingStrategy {
public:
    int fee(int hours, int rate) override {
        return 2 * hours * rate;
    }
};

class HolidayPricing : public PricingStrategy {
public:
    int fee(int hours, int rate) override {
        return ( hours - 1 ) * rate;
    }
};

class NightPricing : public PricingStrategy {
public:
    int fee(int hours, int rate) override {
        return hours * rate / 2;
    }
};


// Observer: anyone who wants to know when the free spots change
class SpotObserver {
public:
    virtual ~SpotObserver() = default;
    virtual void update(string type, int freeSpots) = 0;
};

class DisplayBoard : public SpotObserver {
public:
    void update(string type, int freeSpots) override {
        cout << "BOARD " << type << " " << freeSpots << endl;
    }
};


class ParkingLot {

    map<string, ParkingArea> areas;   // type name -> its area
    map<string, unique_ptr<PricingStrategy>> pricing;   // day -> its pricing rule
    vector<SpotObserver*> observers;   // who to tell (not owned)

    void notifyAll(string type, int freeSpots) {
        for (SpotObserver* observer : observers) {
            observer->update(type, freeSpots);
        }
    }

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

        pricing["WEEKDAY"] = make_unique<WeekdayPricing>();
        pricing["WEEKEND"] = make_unique<WeekendPricing>();
        pricing["HOLIDAY"] = make_unique<HolidayPricing>();
        pricing["NIGHT"] = make_unique<NightPricing>();
    }

    void subscribe(SpotObserver* observer) {
        observers.push_back(observer);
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
            notifyAll(type, area.freeSpots);
        }
        else {
            cout << "FULL " << type << endl;
        }
    }

    void leave(string plate, int hours, string day, PaymentMethod& payment) {
        for (auto& [name, area] : areas) {
            if (area.parked.count(plate)) {
                if (hours < 1) {
                    cout << "ERROR INVALID_HOURS " << plate << endl;
                    return;
                }

                area.leave(plate);
                int fee = pricing[day]->fee(hours, area.rate);
                payment.pay(fee);
                cout << "PAID " << plate << " " << fee << endl;
                notifyAll(name, area.freeSpots);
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

void giveRefund(Refundable& r, int amount) {
    r.refund(amount);
}

unique_ptr<PaymentMethod> createPayment(string method) {
    if (method == "CASH") return make_unique<CashPayment>();
    if (method == "UPI") return make_unique<UPIPayment>();
    if (method == "CARD") return make_unique<CardPayment>();
    if (method == "WALLET") return make_unique<WalletPayment>();
    if (method == "GIFTCARD") return make_unique<GiftCardPayment>();

    return nullptr;   // unknown name
}

int main() {
    int bikeSpots, carSpots, truckSpots, busSpots, n;
    cin >> bikeSpots >> carSpots >> truckSpots >> busSpots >> n;

    DisplayBoard board;   // created before the lot, so it outlives it
    ParkingLot lot(bikeSpots, carSpots, truckSpots, busSpots);
    lot.subscribe(&board);


    for (int i = 0; i < n; i++) {
        string command;
        cin >> command;

        if (command == "PARK") {
            string type, plate;
            cin >> type >> plate;
            lot.park(type, plate);
        }
        else if (command == "LEAVE") {
            string plate, day, method;
            int hours;
            cin >> plate >> hours >> day >> method;

            auto payment = createPayment(method);

            if (payment == nullptr) {
                cout << "ERROR UNKNOWN_PAYMENT " << method << endl;
                continue;
            }

            lot.leave(plate, hours, day, *payment);
        }
        else if (command == "STATUS") {
            lot.status();
        }
    }

    return 0;
}
