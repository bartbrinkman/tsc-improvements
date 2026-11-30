-- Cab display setup for the ChrisTrains NS SLT.
--
-- match: a part of the train's name (the loco name of the RailDriver interface) that selects this file.
match = "NS SLT"

-- The units. Cars in order from one cab car to the other; motor = the car has a traction installation.
local slt4 = { name = "SLT-4", cars = {
    { name = "mABk", motor = true }, { name = "B" }, { name = "mB", motor = true }, { name = "mABk", motor = true } } }
local slt6 = { name = "SLT-6", cars = {
    { name = "mABk", motor = true }, { name = "mB", motor = true }, { name = "B" }, { name = "AB" },
    { name = "mB", motor = true }, { name = "mABk", motor = true } } }

-- number(texts): the unit number a vehicle's model shows, from the texts its scripts set on its
-- displays (a list), or nil for a car without a number. The driven cab sets its number display
-- itself ("2654"). Every cab car sets its running number on its destination display
-- ("002_948449550540"); the model's number display shows the series (the car type digit, 8th of
-- the twelve: 0 to 3 SLT-4, 4 to 9 SLT-6) and the unit (the 10th and 11th digit).
function number(texts)
    for _, t in ipairs(texts) do
        if string.match(t, "^%d%d%d%d$") then return t end
    end
    for _, t in ipairs(texts) do
        local running = string.match(t, "_(%d+)$")
        if running and #running == 12 then
            local series = tonumber(string.sub(running, 8, 8)) <= 3 and "24" or "26"
            return series .. string.sub(running, 10, 11)
        end
    end
    return nil
end

-- car(texts): what a car is, from its running number (the first text): the car type digit.
local types = {
    [0] = { name = "mABk", motor = true }, [1] = { name = "mABk", motor = true }, [2] = { name = "mB", motor = true },
    [3] = { name = "B" }, [4] = { name = "mABk", motor = true }, [5] = { name = "mABk", motor = true },
    [6] = { name = "AB" }, [7] = { name = "B" }, [8] = { name = "mB", motor = true }, [9] = { name = "mB", motor = true } }
function car(texts)
    local running = texts[1] and string.match(texts[1], "(%d+)$")
    if not running or #running ~= 12 then return nil end
    return types[tonumber(string.sub(running, 8, 8))]
end

-- bogies(cars): the unit's bogies, from one end to the other. cars: its cars in that order, each
-- with its name and motor (the car is an engine in the game: it has traction). The SLT runs on
-- Jacobs bogies: one under each end and one shared at each joint (at = 0 .. number of cars). Each
-- motor car has one motor bogie: an end car its outer end bogie, a middle car the joint bogie it
-- shares with the end car next to it (SLT-4 Bo-2-2-Bo-Bo, SLT-6 Bo-Bo-2-2-2-Bo-Bo).
function bogies(cars)
    local n, list = #cars, {}
    for at = 0, n do list[at + 1] = { at = at, motor = false } end
    for i, c in ipairs(cars) do
        if c.motor then
            if i == 1 then list[1].motor = true
            elseif i == n then list[n + 1].motor = true
            elseif i == n - 1 then list[i + 1].motor = true  -- the joint toward the end car
            else list[i].motor = true end                    -- (i == 2: the joint toward the first car)
        end
    end
    return list
end

-- installations(bogies): the unit's traction installations, each at the place (as a bogie's at) of
-- the motor bogies it drives. The SLT has two, one in each half of the unit.
function installations(bogies)
    local n, halves = bogies[#bogies].at, { {}, {} }
    for _, b in ipairs(bogies) do
        if b.motor then table.insert(halves[b.at < n / 2 and 1 or 2], b.at) end
    end
    local list = {}
    for _, h in ipairs(halves) do
        if #h > 0 then
            local sum = 0
            for _, at in ipairs(h) do sum = sum + at end
            table.insert(list, sum / #h)
        end
    end
    return list
end

-- unit(number): the unit for the number its model shows ("2645"), or nil when it is not known here.
function unit(number)
    local series = string.sub(number, 1, 2)
    if series == "24" then return slt4 end
    if series == "26" then return slt6 end
    return nil
end
