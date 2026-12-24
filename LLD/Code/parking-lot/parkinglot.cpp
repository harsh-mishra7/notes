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


// State: what PAY and EXIT do depends on the state the ticket is in
class Ticket;

class TicketState {
public:
    virtual ~TicketState() = default;
    // true = allowed, false = refused (the state prints the error)
    virtual bool pay(Ticket& ticket, int hours) = 0;
    virtual bool exit(Ticket& ticket) = 0;
};

class UnpaidState : public TicketState {
public:
    bool pay(Ticket& ticket, int hours) override;
    bool exit(Ticket& ticket) override;
};

class PaidState : public TicketState {
public:
    bool pay(Ticket& ticket, int hours) override;
    bool exit(Ticket& ticket) override;
};

class ClosedState : public TicketState {
public:
    bool pay(Ticket& ticket, int hours) override;
    bool exit(Ticket& ticket) override;
};

class Ticket {
public:
    string plate;
    string type;

    UnpaidState unpaid;
    PaidState paid;
    ClosedState closed;

    Ticket(string plate, string type) : plate(plate), type(type) {}

    // no copying: current would point into the other ticket
    Ticket(const Ticket&) = delete;
    Ticket& operator=(const Ticket&) = delete;

    void setState(TicketState& state) { current = &state; }

    bool pay(int hours) { return current->pay(*this, hours); }
    bool exit() { return current->exit(*this); }

private:
    TicketState* current = &unpaid;   // every ticket starts unpaid
};

// Unpaid: can pay, cannot exit
bool UnpaidState::pay(Ticket& ticket, int hours) {
    if (hours < 1) {
        cout << "ERROR INVALID_HOURS " << ticket.plate << endl;
        return false;
    }
    ticket.setState(ticket.paid);
    return true;
}

bool UnpaidState::exit(Ticket& ticket) {
    cout << "ERROR NOT_PAID " << ticket.plate << endl;
    return false;
}

// Paid: cannot pay again, can exit
bool PaidState::pay(Ticket& ticket, int) {
    cout << "ERROR ALREADY_PAID " << ticket.plate << endl;
    return false;
}

bool PaidState::exit(Ticket& ticket) {
    ticket.setState(ticket.closed);
    return true;
}

// Closed: the vehicle has gone, nothing is allowed
bool ClosedState::pay(Ticket& ticket, int) {
    cout << "ERROR NOT_PARKED " << ticket.plate << endl;
    return false;
}

bool ClosedState::exit(Ticket& ticket) {
    cout << "ERROR NOT_PARKED " << ticket.plate << endl;
    return false;
}


class ParkingLot {

    map<string, ParkingArea> areas;   // type name -> its area
    map<string, unique_ptr<PricingStrategy>> pricing;   // day -> its pricing rule
    vector<SpotObserver*> observers;   // who to tell (not owned)
    map<string, unique_ptr<Ticket>> tickets;   // plate -> its latest ticket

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
            tickets[plate] = make_unique<Ticket>(plate, type);
            cout << "PARKED " << plate << endl;
            notifyAll(type, area.freeSpots);
        }
        else {
            cout << "FULL " << type << endl;
        }
    }

    bool pay(string plate, int hours, string day, PaymentMethod& payment) {
        if (!tickets.count(plate)) {
            cout << "ERROR NOT_PARKED " << plate << endl;
            return false;
        }

        Ticket& ticket = *tickets[plate];
        if (!ticket.pay(hours)) return false;   // the state refused

        int fee = pricing[day]->fee(hours, areas[ticket.type].rate);
        payment.pay(fee);
        cout << "PAID " << plate << " " << fee << endl;
        return true;
    }

    bool exit(string plate) {
        if (!tickets.count(plate)) {
            cout << "ERROR NOT_PARKED " << plate << endl;
            return false;
        }

        Ticket& ticket = *tickets[plate];
        if (!ticket.exit()) return false;   // the state refused

        ParkingArea& area = areas[ticket.type];
        area.leave(plate);
        notifyAll(ticket.type, area.freeSpots);
        return true;
    }

    // LEAVE = pay and exit in one step
    void leave(string plate, int hours, string day, PaymentMethod& payment) {
        if (pay(plate, hours, day, payment)) {
            exit(plate);
        }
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
        else if (command == "LEAVE" || command == "PAY") {
            string plate, day, method;
            int hours;
            cin >> plate >> hours >> day >> method;

            auto payment = createPayment(method);

            if (payment == nullptr) {
                cout << "ERROR UNKNOWN_PAYMENT " << method << endl;
                continue;
            }

            if (command == "PAY") lot.pay(plate, hours, day, *payment);
            else lot.leave(plate, hours, day, *payment);
        }
        else if (command == "EXIT") {
            string plate;
            cin >> plate;

            if (lot.exit(plate)) {
                cout << "EXITED " << plate << endl;
            }
        }
        else if (command == "STATUS") {
            lot.status();
        }
    }

    return 0;
}
