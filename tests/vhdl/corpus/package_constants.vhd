library ieee;
use ieee.std_logic_1164.all;

package codes is
    type flags_t is record
        Hit  : std_ulogic;
        Code : std_ulogic_vector(3 downto 0);
    end record;
    constant Base_c  : std_ulogic_vector(15 downto 0) := x"a5C3";
    constant low_c   : std_ulogic_vector(1 downto 0) := "01";
    constant pair_c  : std_ulogic_vector(3 downto 0) := low_c & "10";
    constant one_c   : std_ulogic := '1';
    constant sim_c   : boolean := false;
    constant mask_c  : std_ulogic_vector(3 downto 0);
    constant empty_c : flags_t := (HIT => one_c, code => pair_c);
end package codes;

package body codes is
    constant mask_c : std_ulogic_vector(3 downto 0) := (others => '1');
end package body codes;

library ieee;
use ieee.std_logic_1164.all;
use work.codes.all;

entity package_constants is
    generic (EN : boolean := true);
    port (
        Sel   : in  std_ulogic_vector(1 downto 0);
        din   : in  std_ulogic_vector(3 downto 0);
        q     : out std_ulogic_vector(3 downto 0);
        upper : out std_ulogic_vector(7 downto 0);
        hit   : out std_ulogic;
        code  : out std_ulogic_vector(3 downto 0);
        branch : out std_ulogic_vector(3 downto 0)
    );
end entity package_constants;

architecture rtl of package_constants is
    signal Result : std_ulogic_vector(3 downto 0);
    signal found  : flags_t;
begin
    taken: if EN or (EN and sim_c) generate
        branch <= din;
    end generate;

    skipped: if not (EN or (EN and sim_c)) generate
        branch <= not din;
    end generate;

    upper <= base_c(15 downto 8);
    q <= result and MASK_C;
    found <= empty_c;
    hit <= Found.hit;
    code <= found.CODE;

    process (sel, din)
    begin
        case sel is
            when LOW_C  => RESULT <= DIN xor pair_c;
            when "10"   => result <= base_C(3 downto 0);
            when others => result <= Din;
        end case;
    end process;
end architecture rtl;
