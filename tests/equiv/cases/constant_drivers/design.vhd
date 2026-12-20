-- Constants driven onto signals that processes also write: a parameter's width of zeros, a
-- variable's constant, and bits picked by a generate variable. Verilog must set each one.
library ieee;
use ieee.std_logic_1164.all;

entity constant_drivers is
    generic (W : natural := 4; N : natural := 2);
    port (
        a     : in  std_logic;
        fill  : out std_logic_vector(W - 1 downto 0);
        held  : out std_logic;
        lanes : out std_logic_vector(2 * N - 1 downto 0);
        both  : out std_logic_vector(1 downto 0)
    );
end entity;

architecture rtl of constant_drivers is
    signal wide : std_logic_vector(W - 1 downto 0);
    signal pair : std_logic_vector(2 * N - 1 downto 0);
begin
    zeros : process (a)
    begin
        wide <= (others => '0');
    end process;
    fill <= wide;

    constant_variable : process (all)
        variable v : std_logic;
    begin
        v := '1';
        held <= v;
    end process;

    each : for i in 0 to N - 1 generate
        process (a)
        begin
            pair(i) <= a;
        end process;
        pair(N + i) <= '1';
    end generate;
    lanes <= pair;

    first : process (a)
        variable t : std_logic;
    begin
        t := not a;
        both(0) <= t;
    end process;

    second : process (a)
        variable t : std_logic;
    begin
        t := a;
        both(1) <= t;
    end process;
end architecture;
