# Parking Lot: Problem Statement (Version 1)

## The problem

Write a program for a small parking lot. Vehicles arrive, park in a free spot, and pay when they leave.

## Requirements

1. The lot has a fixed number of **bike spots** and **car spots**, chosen when the lot is created.
2. Every vehicle has a **number plate** and a **type** (bike or car).
3. A bike can only use a bike spot, and a car can only use a car spot.
4. When a vehicle arrives:
   - if a spot of its type is free, it parks and takes that spot
   - if not, it is turned away with a message
5. When a vehicle leaves:
   - its spot becomes free again
   - it pays **hours parked × hourly rate**
6. You can ask how many spots of each type are free.

| Vehicle | Rate per hour |
|---|---|
| Bike | 10 |
| Car | 20 |

## Rules for odd cases

- The same number plate can't be parked twice at the same time.
- If a vehicle that isn't parked tries to leave, show an error message and charge nothing.
- Hours are whole numbers, 1 or more. Anything else is rejected, and the vehicle stays parked.

## Keep it simple

- Pass the hours in as a number when the vehicle leaves. No real clock.
- Call everything from `main()`. No menu or user input.
- Keep everything in memory. No files or database.
- One file: `parkinglot.cpp`.

**Not in this version:** multiple floors, other vehicle types, payment methods, discounts, multiple threads.

## Example

A lot with **1 bike spot** and **2 car spots**. The exact wording of the messages is up to you.

| # | Action | Expected result |
|---|---|---|
| 1 | Car `KA-01` arrives | Parked. Free: 1 bike, 1 car |
| 2 | Car `KA-02` arrives | Parked. Free: 1 bike, 0 car |
| 3 | Car `KA-03` arrives | Turned away, car spots are full |
| 4 | Bike `KA-04` arrives | Parked. Free: 0 bike, 0 car |
| 5 | Car `KA-01` leaves after 3 hours | Pays 60. Free: 0 bike, 1 car |
| 6 | Car `KA-03` arrives again | Parked. Free: 0 bike, 0 car |
| 7 | Car `KA-02` arrives again | Error, already parked |
| 8 | Bike `KA-04` leaves after 2 hours | Pays 20. Free: 1 bike, 0 car |
| 9 | Vehicle `KA-99` leaves after 1 hour | Error, not parked here |
| 10 | Car `KA-02` leaves after 0 hours | Error, invalid hours. Still parked |

## Done when

- [ ] It compiles with no warnings: `g++ -std=c++17 -Wall parkinglot.cpp -o parkinglot`
- [ ] `main()` runs all 10 steps above and the results match

## Ground rule

Write it the first way that comes to mind. Don't use SOLID or design patterns, and don't plan for future features. The goal is working code, not neat code.

## My notes

Fill this in while coding:

- What was confusing?
- Which part am I unhappy with?
- Did I copy and paste anything?
