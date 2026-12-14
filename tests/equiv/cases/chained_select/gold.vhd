library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity chained_select is
    port (
        d    : in  std_logic_vector(15 downto 0);
        bit2 : out std_logic;
        mid  : out std_logic_vector(3 downto 0);
        msb  : out std_logic;
        mem1 : out std_logic_vector(3 downto 0);
        mbit : out std_logic;
        wide : out signed(7 downto 0);
        flag : out std_logic
    );
end entity chained_select;

architecture rtl of chained_select is
    type bus_t is record
        addr : std_logic_vector(15 downto 0);
        data : signed(7 downto 0);
    end record;
    type mem_t is array (0 to 1) of std_logic_vector(7 downto 0);
    signal req : bus_t;
    signal mem : mem_t;
begin
    req.addr <= d;
    req.data <= signed(d(15 downto 8));
    mem(0)   <= d(7 downto 0);
    mem(1)   <= d(15 downto 8);

    bit2 <= req.addr(2);
    mid  <= req.addr(11 downto 8);
    msb  <= req.data(7);
    mem1 <= mem(1)(5 downto 2);
    mbit <= mem(0)(6);
    wide <= resize(req.data(3 downto 0), 8);
    flag <= '1' when req.addr(3 downto 0) = "0101" and req.addr(15) = '1' else '0';
end architecture rtl;
