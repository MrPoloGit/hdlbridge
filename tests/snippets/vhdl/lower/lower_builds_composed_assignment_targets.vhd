library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity composed_target is
    port (
        clk   : in  std_logic;
        d     : in  std_logic_vector(7 downto 0);
        split : out std_logic_vector(7 downto 0);
        rec_o : out std_logic_vector(7 downto 0);
        mem_o : out std_logic_vector(7 downto 0);
        reg_o : out std_logic_vector(7 downto 0);
        sgn   : out signed(7 downto 0)
    );
end entity composed_target;

architecture rtl of composed_target is
    type pair_t is record
        data : std_logic_vector(7 downto 0);
        num  : signed(7 downto 0);
    end record;
    type mem_t is array (0 to 1) of std_logic_vector(7 downto 0);
    type pairs_t is array (0 to 1) of pair_t;
    signal rec   : pair_t;
    signal mem   : mem_t;
    signal pairs : pairs_t;
    signal acc   : std_logic_vector(7 downto 0);
begin
    split(7 downto 4) <= d(3 downto 0);
    split(3 downto 0) <= d(7 downto 4);

    rec.data(7 downto 2) <= d(5 downto 0);
    rec.data(1)          <= d(7);
    rec.data(0)          <= d(6);
    rec_o <= rec.data;

    rec.num(3 downto 0) <= signed(d(3 downto 0));
    rec.num(7 downto 4) <= (others => '0');
    sgn <= rec.num;

    mem(0)(7 downto 4) <= d(7 downto 4);
    mem(0)(3 downto 0) <= (others => d(0));
    mem(1)             <= d;
    pairs(0).data <= mem(0);
    pairs(1).data <= mem(1);
    mem_o <= pairs(0).data xor pairs(1).data;

    partial : process (clk)
        variable v : std_logic_vector(7 downto 0);
    begin
        if rising_edge(clk) then
            v(7 downto 4) := d(3 downto 0);
            v(3 downto 0) := acc(7 downto 4);
            acc(7 downto 1) <= v(6 downto 0);
            acc(0) <= v(7);
        end if;
    end process partial;
    reg_o <= acc;
end architecture rtl;
