#include <iostream>

using namespace std;




class ParkingLot { 

    int totalBikeSpots, totalCarSpots;
    int avlBikeSpots, avlCarSpots;

    set parkedCars, parkedBikes;

    ParkingLot(int bikeSpots, int carSpots) {
        this->totalBikeSpots = bikeSpots;
        this->totalCarSpots = carSpots;
        avlCarSpots = carSpots;
        avlBikeSpots = bikeSpots;
    }

    void park(string type, string plate){
        if (type == 'CAR'){

            if (parkedCars.find(plate)){
                //print already parked
            }

            if (avlCarSpots>0){
                cout<<"PARKED "<<plate<<endl;
                avlBikeSpots--;
            }
            else{
                cout<<"FULL "<<type<<endl;
            }
        }
        else if (type == 'BIKE'){
            if (parkedCars.find(plate)){
                //print already parked
            }

            if (avlBikeSpots>0){
                cout<<"PARKED "<<plate<<endl;
                avlBikeSpots--;
            }
            else{
                cout<<"FULL "<<type<<endl;
            }
        }
        else {
            cout<<"Invalid type"<<endl;
        }
    }

    void leave(string plate, int hours){

        if (!parkedCars.find(plate) and !parkedBikes(plate)){
            // this plate is not parked
        }

        if (hour<1){
            cout << invalid
        }

        if (parkedBikes.find(plate)){
            avlBikeSpots++;
            parkedBikes.remove(plate);
            cout << ........
            return ;
        }

        if (parkedCars.find(plate)){
            avlCarSpots++;
            parkedBikes.remove(plate);
            cout << .........
            return;
        }


    }

    void status(){
        FREE BIKE <count> CAR <count>;
    }








}







int main() {
    return 0;
}
